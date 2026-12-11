// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#include "guest_cpu.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "shutdown_state.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace temp_recomp {
namespace {

enum class State { away, ready, running };  // away: sleeping or working in the host without the processor

struct Worker {
    const void* owner = nullptr;
    const std::atomic<int>* thread_priority = nullptr;
    const std::atomic<int>* suspend_count = nullptr;
    HANDLE thread = nullptr;
    int priority = GuestCpu::kNormalPriority;
    std::atomic<int> inside{0};  // host calls this thread is in; others read it while the thread is stopped
    std::atomic<State> state{State::away};  // written under the lock
    bool frozen = false;         // stopped inside guest code
    bool suspended = false;      // NtSuspendThread
    void Refresh() noexcept {
        priority = thread_priority->load();
        suspended = suspend_count->load() > 0;
    }
    int64_t turn = 0;            // smaller runs first at equal priority
    std::condition_variable wake;
};

std::mutex g_lock;
std::vector<Worker*> g_workers;
Worker* g_running = nullptr;
int64_t g_last_turn = 0, g_first_turn = 0;
GuestCpu::Clock::time_point g_slice;
std::atomic<bool> g_wanted{false};  // the running thread should give way at its next host call
bool g_abandoned = false;
GuestCpu::InGuestCode g_in_guest_code = nullptr;
PTP_TIMER g_slice_timer = nullptr;
thread_local Worker* t_self = nullptr;

Worker* Best() {
    Worker* best = nullptr;
    for (Worker* w : g_workers)
        if (w->state == State::ready && !w->suspended &&
            (!best || w->priority > best->priority || (w->priority == best->priority && w->turn < best->turn)))
            best = w;
    return best;
}

void ArmSliceTimer(std::chrono::microseconds delay) {
    if (!g_slice_timer) return;
    LARGE_INTEGER due;
    due.QuadPart = -std::max<int64_t>(delay.count() * 10, 1);
    FILETIME time{due.LowPart, DWORD(due.HighPart)};
    ::SetThreadpoolTimer(g_slice_timer, &time, 0, 0);
}

void NoteWanted() {
    const Worker* best = g_running ? Best() : nullptr;
    // A thread stopped inside guest code cannot ask for its next turn itself.
    if (best && best->frozen && best->priority >= g_running->priority)
        ArmSliceTimer(best->priority > g_running->priority
                          ? std::chrono::microseconds(0)
                          : std::chrono::ceil<std::chrono::microseconds>(g_slice + GuestCpu::kQuantum -
                                                                         GuestCpu::Clock::now()));
    g_wanted.store(g_running && (g_running->suspended || (best && best->priority > g_running->priority)),
                   std::memory_order_relaxed);
}

void Grant(Worker& w) {
    g_running = &w;
    g_slice = GuestCpu::Clock::now();
    w.state = State::running;
    if (w.frozen) {
        w.frozen = false;
        ::ResumeThread(w.thread);
    } else {
        w.wake.notify_one();
    }
    NoteWanted();
}

void Dispatch() {
    if (g_running) return;
    if (Worker* best = Best()) Grant(*best);
}

// A thread that lost the processor to a better one is next in line at its own
// priority; one that used up its time goes to the end.
void MakeReady(Worker& w, bool first) {
    w.state = State::ready;
    w.turn = first ? --g_first_turn : ++g_last_turn;
}

// Nothing here may take a lock or allocate while the thread is stopped: it can
// hold any of them.
bool Freeze(Worker& w) {
    if (w.inside.load(std::memory_order_relaxed)) return false;
    if (::SuspendThread(w.thread) == DWORD(-1)) return false;
    CONTEXT context;
    context.ContextFlags = CONTEXT_CONTROL;
    const bool stopped = ::GetThreadContext(w.thread, &context) && !w.inside.load(std::memory_order_relaxed) &&
                         g_in_guest_code(context.Rip);
    if (!stopped) ::ResumeThread(w.thread);
    return stopped;
}

void CALLBACK SliceEnded(PTP_CALLBACK_INSTANCE, PVOID, PTP_TIMER) {
    std::lock_guard lock(g_lock);
    Worker* best = g_abandoned || !g_running ? nullptr : Best();
    if (!best || !best->frozen || best->priority < g_running->priority) return;
    const bool better = best->priority > g_running->priority;
    if (!better && GuestCpu::Clock::now() < g_slice + GuestCpu::kQuantum) return NoteWanted();
    Worker& stopped = *g_running;
    if (Freeze(stopped)) {
        stopped.frozen = true;
        MakeReady(stopped, better);
        return Grant(*best);
    }
    g_wanted.store(true, std::memory_order_relaxed);
    ArmSliceTimer(std::chrono::microseconds(500));
}

void AbandonLocked() {
    g_abandoned = true;
    g_running = nullptr;
    g_wanted.store(false, std::memory_order_relaxed);
    for (Worker* w : g_workers) {
        if (w->frozen) ::ResumeThread(w->thread);
        w->frozen = false;
        w->state = State::running;
        w->wake.notify_all();
    }
}

void Acquire(Worker& self, std::unique_lock<std::mutex>& lock) {
    using namespace std::chrono;
    unsigned tries = 0;
    while (self.state != State::running) {
        if (g_abandoned || ShutdownRequested()) return AbandonLocked();
        Dispatch();
        if (self.state == State::running) return;
        auto again = GuestCpu::Clock::now() + milliseconds(50);
        if (g_running && Best() == &self && self.priority >= g_running->priority) {
            const bool better = self.priority > g_running->priority;
            const auto due = g_slice + GuestCpu::kQuantum;
            if (better || GuestCpu::Clock::now() >= due) {
                Worker& stopped = *g_running;
                if (Freeze(stopped)) {
                    stopped.frozen = true;
                    MakeReady(stopped, better);
                    g_running = nullptr;
                    return Grant(self);
                }
                // In host code: it gives way when that returns. Guest code's small helpers look the same.
                g_wanted.store(true, std::memory_order_relaxed);
                if (++tries < 64) {
                    lock.unlock();
                    ::SwitchToThread();
                    lock.lock();
                    continue;
                }
                again = GuestCpu::Clock::now() + microseconds(500);
            } else {
                again = std::min(again, due);
            }
        }
        self.wake.wait_until(lock, again);
    }
}

void GiveWay(Worker& self, std::unique_lock<std::mutex>& lock, bool first) {
    MakeReady(self, first);
    g_running = nullptr;
    Acquire(self, lock);
}

void EnterHost() noexcept {
    Worker* self = t_self;
    if (!self) return;
    self->inside.store(self->inside.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    std::atomic_signal_fence(std::memory_order_seq_cst);
}

void LeaveHost() noexcept {
    Worker* self = t_self;
    if (!self) return;
    const int inside = self->inside.load(std::memory_order_relaxed);
    if (inside == 1) {
        if (self->state != State::running) {
            std::unique_lock lock(g_lock);
            if (self->state == State::away) MakeReady(*self, false);
            Acquire(*self, lock);
        } else if (g_wanted.load(std::memory_order_relaxed)) {
            std::unique_lock lock(g_lock);
            const Worker* best = g_running == self ? Best() : nullptr;
            const bool used_up = GuestCpu::Clock::now() >= g_slice + GuestCpu::kQuantum;
            if (g_running == self && self->suspended) GiveWay(*self, lock, true);
            else if (best && best->priority > self->priority) GiveWay(*self, lock, true);
            else if (best && best->priority == self->priority && used_up) GiveWay(*self, lock, false);
            else NoteWanted();
        }
    }
    std::atomic_signal_fence(std::memory_order_seq_cst);
    self->inside.store(inside - 1, std::memory_order_relaxed);
}

void Block() noexcept {
    Worker* self = t_self;
    // Only inside a runtime call, whose end takes the processor back before guest code runs again.
    if (!self || !self->inside.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(g_lock);
    if (g_abandoned || self->state != State::running) return;
    self->state = State::away;
    g_running = nullptr;
    Dispatch();
}

void CallGuest() noexcept {
    Worker* self = t_self;
    if (!self || self->state == State::running) return;
    std::unique_lock lock(g_lock);
    if (self->state == State::away) MakeReady(*self, false);
    Acquire(*self, lock);
}

constexpr GuestCpuGate kGate{EnterHost, LeaveHost, Block, CallGuest};

// The executable's unwind table says where each function ends. Windows' own lookup takes a lock that a stopped
// thread can hold, so the table is read here.
struct Code {
    uint64_t base = 0, size = 0;
    const RUNTIME_FUNCTION* begin = nullptr;
    const RUNTIME_FUNCTION* end = nullptr;
    std::vector<uint32_t> functions;  // sorted starts of the recompiled functions, from base
} g_code;

bool InRecompiledCode(uint64_t address) noexcept {
    if (address < g_code.base || address - g_code.base >= g_code.size) return false;
    const auto at = uint32_t(address - g_code.base);
    const auto next = std::upper_bound(g_code.functions.begin(), g_code.functions.end(), at);
    if (next == g_code.functions.begin()) return false;
    const uint32_t start = next[-1];
    const auto* after = std::upper_bound(g_code.begin, g_code.end, at,
                                         [](uint32_t value, const RUNTIME_FUNCTION& f) { return value < f.BeginAddress; });
    if (after == g_code.begin) return false;
    const RUNTIME_FUNCTION& last = after[-1];
    if (at < last.EndAddress) return last.BeginAddress == start;
    // Functions without a frame have no entry. This one starts after every entry below the address.
    return start >= last.EndAddress;
}

Worker* Find(const void* owner) {
    for (Worker* w : g_workers)
        if (w->owner == owner) return w;
    return nullptr;
}

}  // namespace

void GuestCpu::Enable(InGuestCode in_guest_code) {
    g_in_guest_code = in_guest_code;
    if (!g_slice_timer) g_slice_timer = ::CreateThreadpoolTimer(SliceEnded, nullptr, nullptr);
    GuestCpuGate::Activate(kGate);
}

void GuestCpu::Enable(std::vector<uint64_t> functions) {
    const auto* image = reinterpret_cast<const uint8_t*>(::GetModuleHandleW(nullptr));
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
        image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    const auto& table = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    g_code.base = reinterpret_cast<uint64_t>(image);
    g_code.size = headers->OptionalHeader.SizeOfImage;
    g_code.begin = reinterpret_cast<const RUNTIME_FUNCTION*>(image + table.VirtualAddress);
    g_code.end = g_code.begin + table.Size / sizeof(RUNTIME_FUNCTION);
    for (uint64_t address : functions)
        if (address >= g_code.base && address - g_code.base < g_code.size)
            g_code.functions.push_back(uint32_t(address - g_code.base));
    std::sort(g_code.functions.begin(), g_code.functions.end());
    Enable(InRecompiledCode);
}

void GuestCpu::Join(const void* owner, const std::atomic<int>& priority, const std::atomic<int>& suspend_count) {
    auto self = std::make_unique<Worker>();
    self->owner = owner;
    self->thread_priority = &priority;
    self->suspend_count = &suspend_count;
    if (!::DuplicateHandle(::GetCurrentProcess(), ::GetCurrentThread(), ::GetCurrentProcess(), &self->thread,
                           THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, 0))
        return;  // runs beside the others, as without the scheduler
    self->inside.store(1, std::memory_order_relaxed);  // until it has the processor
    std::unique_lock lock(g_lock);
    self->Refresh();
    g_workers.push_back(self.get());
    t_self = self.release();
    MakeReady(*t_self, false);
    Acquire(*t_self, lock);
    std::atomic_signal_fence(std::memory_order_seq_cst);
    t_self->inside.store(0, std::memory_order_relaxed);
}

void GuestCpu::Leave() noexcept {
    if (!t_self) return;
    t_self->inside.store(1, std::memory_order_relaxed);
    std::atomic_signal_fence(std::memory_order_seq_cst);
    const std::unique_ptr<Worker> self(std::exchange(t_self, nullptr));
    std::lock_guard lock(g_lock);
    std::erase(g_workers, self.get());
    if (g_running == self.get()) g_running = nullptr;
    Dispatch();
    ::CloseHandle(self->thread);
}

void GuestCpu::Refresh(const void* owner) noexcept {
    std::lock_guard lock(g_lock);
    if (Worker* w = Find(owner)) {
        w->Refresh();
        Dispatch();
        NoteWanted();
    }
}

void GuestCpu::YieldTurn() noexcept {
    Worker* self = t_self;
    if (!self) return;
    std::unique_lock lock(g_lock);
    if (g_running != self) return;
    const Worker* best = Best();
    if (best && best->priority >= self->priority) GiveWay(*self, lock, false);
}

void GuestCpu::Abandon() noexcept {
    std::lock_guard lock(g_lock);
    if (GuestCpuGate::Active()) AbandonLocked();
}

}  // namespace temp_recomp
