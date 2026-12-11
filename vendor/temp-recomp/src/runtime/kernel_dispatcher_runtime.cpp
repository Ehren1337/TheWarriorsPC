/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <span>

#include "audio/cursor_progress.h"
#include "core/guest_execution_scope.h"
#include "core/log.h"
#include "core/profile.h"
#include "guest_dispatch.h"
#include "guest_kernel_memory.h"
#include "kernel_object_services.h"
#include "kernel_status.h"
#include "kernel_thread.h"
#include "kernel/native_movie_wait.h"
#include "kernel/presented_frame_wait.h"
#include "host_frame_pacer.h"
#include "guest_time.h"
#include "host_write_exclusion.h"
#include "kernel_object_table.h"
#include "kernel_dispatcher.h"
#include "kernel_timer_queue.h"
#include "kernel_dpc_queue.h"
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "kernel/signal_input_capture.h"
#endif

namespace kernel {

namespace {

std::mutex g_dispatch;
std::condition_variable g_absolute_delay_cv;
uint64_t g_clock_generation = 0;  // under g_dispatch
void NotifyObject(Object& object);
void NotifyDispatcherAll();

temp_recomp::KernelObjectTable g_object_table;

bool DirectSmallHandlesEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("TEMP_RECOMP_DIRECT_SMALL_HANDLES");
        if (!value || !std::strcmp(value, "1")) return true;
        if (!std::strcmp(value, "0")) return false;
        throw std::invalid_argument("TEMP_RECOMP_DIRECT_SMALL_HANDLES must be 0 or 1");
    }();
    return enabled;
}

struct DispatcherMemory {
    uint8_t ReadType(uint32_t guest) const { return G<uint8_t>(guest); }
    uint32_t ReadWord(uint32_t guest) const { return R32(guest); }
    void WriteWord(uint32_t guest, uint32_t value) const { W32(guest, value); }
    void UnknownType(uint8_t type, uint32_t guest) const {
        LOGW("objects: unknown dispatcher type %u at %08X", type, guest);
        if (Current()) LogGuestStack(*Current()->ctx, 64);
    }
};

}  // namespace

std::mutex& DispatchLock() { return g_dispatch; }
void SignalChanged() { NotifyDispatcherAll(); }
void SignalChanged(Object& object) { NotifyObject(object); }

uint32_t NewHandle(ObjectRef obj) {
    return g_object_table.NewHandle(std::move(obj), DirectSmallHandlesEnabled());
}

ObjectRef FromHandle(uint32_t handle) {
    if (handle == 0xFFFFFFFE) return CurrentRef();  // NtCurrentThread pseudo handle
#ifdef __clang__
    [[clang::always_inline]]
#endif
    return g_object_table.FromHandle(handle, DirectSmallHandlesEnabled());
}

bool CloseHandle(uint32_t handle) {
    return g_object_table.CloseHandle(handle, DirectSmallHandlesEnabled());
}

uint32_t DuplicateHandle(uint32_t handle) {
    if (handle == 0xFFFFFFFE) {
        auto object = CurrentRef();
        return object ? NewHandle(std::move(object)) : 0;
    }
    return g_object_table.DuplicateHandle(handle, DirectSmallHandlesEnabled());
}

void ReferenceGuestObject(ObjectRef obj) { g_object_table.ReferenceGuestObject(obj); }
void DereferenceGuestObject(uint32_t guest) { g_object_table.DereferenceGuestObject(guest); }

void Bind(ObjectRef obj, uint32_t guest) { g_object_table.BindStrong(obj, guest, DispatcherMemory{}); }
void BindWeak(ObjectRef obj, uint32_t guest) { g_object_table.BindWeak(obj, guest, DispatcherMemory{}); }
void UnbindWeak(const Object& obj) { g_object_table.UnbindWeak(obj); }
void UnbindStrong(const Object& obj) { g_object_table.UnbindStrong(obj); }
ObjectRef FromPointer(uint32_t guest) { return g_object_table.FromPointer(guest, DispatcherMemory{}); }

ObjectRef FindNamed(std::string name) { return g_object_table.FindNamed(std::move(name)); }

uint32_t CreateNamedHandle(std::string name, ObjType type, uint32_t attributes,
                           const std::function<ObjectRef()>& create, uint32_t& handle) {
    return g_object_table.CreateNamedHandle(std::move(name), type, attributes,
                                           DirectSmallHandlesEnabled(), create, handle);
}

void MakeTemporaryObject(uint32_t guest) { g_object_table.MakeTemporary(guest); }

void SetSignal(Object& o, int32_t v) {
    o.signal = v;
    if (o.guest) {
        const auto write = temp_recomp::HostWriteExclusion::AdmitNativeStore(HostPtr(o.guest + 4), 4);
        W32(o.guest + 4, uint32_t(v));
    }
}

static uint32_t Me() {
    Thread* t = Current();
    return t ? t->ethread : 1;
}

#include "kernel/dispatcher_waits.inc"

int64_t Now100ns() {
    return temp_recomp::HostGuestClock::SystemTime();
}

int64_t ToDeadline(int64_t due) {
    return temp_recomp::HostGuestClock::Deadline(due);
}

bool WaitAbsoluteDelay(int64_t due_100ns, bool alertable) {
    using namespace std::chrono;
    std::unique_lock lock(g_dispatch);
    auto deadline = steady_clock::time_point(nanoseconds(ToDeadline(due_100ns)));
    const auto now = steady_clock::now();
    if (now >= deadline) return true;
    if (alertable) deadline = std::min(deadline, now + milliseconds(2));
    [[maybe_unused]] const guest_execution::Park parked;
    g_absolute_delay_cv.wait_until(lock, deadline);
    return false;
}

static bool PollWaitFastEnabled() {
    static const bool enabled=[] {
        const char* value=std::getenv("TEMP_RECOMP_POLL_WAIT_FAST");
        if(!value||!std::strcmp(value,"1"))return true;
        if(!std::strcmp(value,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_POLL_WAIT_FAST must be 0 or 1");
    }();
    return enabled;
}

// ObjectRef storage is borrowed for this complete synchronous call. A blocked
// registration keeps the same view only until it detaches under g_dispatch.
static uint32_t WaitForObjects(std::span<const ObjectRef> objs, bool wait_all, int64_t timeout, bool alertable, bool reset_event = false) {
    using namespace std::chrono;
    Thread* self = Current();
    uint32_t me = Me();
    bool infinite = timeout == INT64_MAX;
    const bool immediate = timeout == 0 && PollWaitFastEnabled();
    const bool absolute = !infinite && timeout > 0;
    int64_t deadline = infinite || immediate || absolute ? 0 : ToDeadline(timeout);
    std::unique_lock<std::mutex> lock(g_dispatch);
    uint64_t clock_generation = absolute ? g_clock_generation : 0;
    if (absolute) deadline = ToDeadline(timeout);
    // A fresh display-event wait clears and registers under the same dispatcher
    // lock. A tick cannot slip between reset and registration, or be lost if the
    // producer subsequently clears its event before this thread is scheduled.
    if (reset_event) SetSignal(*objs.front(), 0);
    DispatcherWaiter registration(g_dispatcher_waits); // Detaches before lock destruction on every return.
    for (;;) {
        if (const auto result = registration.Result()) return kWait0 + *result;
        if (const auto ready = temp_recomp::TakeReadyWait(objs, wait_all, me, SetSignal)) return kWait0 + *ready;
        if (alertable && self) {
            bool pending;
            {
                std::lock_guard<std::mutex> al(self->apc_lock);
                pending = !self->apcs.empty();
            }
            if (pending) {
                registration.Detach(); // An APC can make a nested dispatcher wait.
                lock.unlock();
                RunApcs(*self);
                return kUserApc;
            }
        }
        if (!infinite) {
            // A zero timeout polls after real object/APC checks;it needs no clock.
            if (immediate) return kTimeout;
            if (absolute && clock_generation != g_clock_generation) {
                clock_generation = g_clock_generation;
                deadline = ToDeadline(timeout);
            }
            const int64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
            if (now >= deadline) return kTimeout;
        }
        TEMP_XBE_ZONE("Native kernel object wait");
        if (!registration.Attached()) {
            auto** apc_wake = alertable && self ? &self->dispatcher_wait : nullptr;
            registration.Attach(objs, wait_all, me, g_thread_wait_cv, apc_wake);
        }
        // The targeted registry reserves signals under g_dispatch. APC enqueue
        // also takes that lock to deliver a wake. Recheck readiness after every wake.
        [[maybe_unused]] const guest_execution::Park parked;
        if (infinite) {
            g_thread_wait_cv.wait(lock);
        } else {
            g_thread_wait_cv.wait_until(lock, steady_clock::time_point(nanoseconds(deadline)));
        }
    }
}

static uint32_t WaitFor(const std::vector<ObjectRef>& objs, bool wait_all, int64_t timeout, bool alertable, bool reset_event = false) {
    return WaitForObjects(objs,wait_all,timeout,alertable,reset_event);
}

uint32_t Wait(const std::vector<ObjectRef>& objs, bool wait_all, int64_t timeout, bool alertable) {
    SuspendPoint();
    uint32_t r = WaitFor(objs, wait_all, timeout, alertable);
    SuspendPoint();
    return r;
}

// The import's local ObjectRef retains this object across the full synchronous
// call,including blocked registration. Existing vector callers keep their ABI.
uint32_t WaitOne(const ObjectRef& obj, int64_t timeout, bool alertable) {
    if(!PollWaitFastEnabled())return Wait({obj},false,timeout,alertable);
    SuspendPoint();
    const uint32_t status=WaitForObjects({&obj,1},false,timeout,alertable);
    SuspendPoint();
    return status;
}

uint32_t WaitForNextEvent(const ObjectRef& event) {
    if (!event || event->type != ObjType::Event || !event->notification)
        throw std::invalid_argument("Fresh wait requires a notification event");
    SuspendPoint();
    uint32_t status;
    {
        const ObjectRef retained = event;
        status = WaitForObjects({&retained, 1}, false, INT64_MAX, false, true);
    }
    SuspendPoint();
    return status;
}

int32_t SetEvent(Object& o) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 1);
    NotifyObject(o);
    return old;
}

int32_t ResetEvent(Object& o) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 0);
    return old;
}

int32_t PulseEvent(Object& o) {
    // waiters already blocked cannot be told apart here, so a pulse behaves like set for one pass
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 1);
    NotifyObject(o);
    return old;
}

namespace {
template<bool Observe>
int32_t ReleaseSemaphoreImpl(Object& o, int32_t count, uint32_t& status, SemaphoreReleaseObservation* observation) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    if constexpr (Observe) {
        if (o.type != ObjType::Semaphore || o.limit <= 0 || old < 0 || old > o.limit || count <= 0)
            throw std::invalid_argument("Native semaphore transition is not qualified");
        *observation = {old,old,old,o.limit,old,false};
    }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::KernelSignalCapture::Before(old,o.limit);
#endif
    // Count and limit are signed32 values. Do the addition before narrowing so
    // a large positive release cannot wrap and bypass the semaphore limit.
    const int64_t next = int64_t(old) + count;
    if ((o.limit && next > o.limit) || next > INT32_MAX || next < INT32_MIN) {
        status = kSemaphoreLimitExceeded;
        return old;
    }
    SetSignal(o, int32_t(next));
    if constexpr (Observe) observation->after_signal = o.signal;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::KernelSignalCapture::After(o.signal);
#endif
    status = kSuccess;
    NotifyObject(o);
    if constexpr (Observe) {
        observation->after_notification = o.signal;
        observation->notified = true;
    }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::KernelSignalCapture::AfterNotification(o.signal);
#endif
    return old;
}
}

int32_t ReleaseSemaphore(Object& o, int32_t count, uint32_t& status) {
    return ReleaseSemaphoreImpl<false>(o,count,status,nullptr);
}

int32_t ReleaseSemaphoreObserved(Object& o, int32_t count, uint32_t& status, SemaphoreReleaseObservation& observation) {
    return ReleaseSemaphoreImpl<true>(o,count,status,&observation);
}

int32_t ReleaseMutant(Object& o, uint32_t& status) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    uint32_t me = Me();
    if (o.owner != me) {
        status = kMutantNotOwned;
        return o.signal;
    }
    int32_t old = o.signal;
    if (--o.recursion == 0) {
        o.owner = 0;
        SetSignal(o, 1);
        NotifyObject(o);
    }
    status = kSuccess;
    return old;
}

void WaitAfterIdleMovie(const temp_recomp::MovieWaitPass& pass, uint32_t result) noexcept try {
#ifdef _WIN32
    using Pass = temp_recomp::MovieWaitPass;
    const auto handle = pass.ReadyHandle(result,Pass::Clock::now());
    if (!handle) return;
    const auto video = FromHandle(handle);
    const auto audio_handle = pass.AudioHandle();
    const auto sound = audio_handle ? FromHandle(audio_handle) : ObjectRef{};
    if (!video || (audio_handle && (!sound || sound == video))) return;
    {
        const std::lock_guard lock(g_dispatch);
        const auto is_free = [](const Object& object) {
            // A previously owned recursive mutex can survive a balanced pass.
            return object.type == ObjType::Mutant && !object.recursion && !object.owner && object.signal == 1;
        };
        if (!is_free(*video) || (sound && !is_free(*sound))) return;
    }
    const auto now = Pass::Clock::now();
    if (!pass.ReadyHandle(result,now)) return;
    if (sound) {
        static thread_local audio::CursorProgress::Wait wait;
        [[maybe_unused]] const guest_execution::Park parked;
        if (wait.Until(audio::direct_sound_cursor_progress,pass.AudioGeneration(),now+Pass::Quantum)) {
            static thread_local bool reported = false;
            if (!reported) {
                reported = true;
                LOGR("native movie audio wait: original refill check completed and both mutexes released");
            }
        }
        return;
    }
    static thread_local temp_recomp::FramePacingTimer<temp_recomp::Win32FrameTimerApi> timer;
    [[maybe_unused]] const guest_execution::Park parked;
    if (timer.Wait(Pass::Quantum)) {
        static thread_local bool reported = false;
        if (!reported) {
            reported = true;
            LOGR("native movie wait: original idle callback completed and mutex released");
        }
    }
#else
    (void)pass;
    (void)result;
#endif
} catch (...) {
    // An unavailable native wait leaves the ordinary guest retry in charge.
}

namespace {
PresentedFrameProgress g_presented_frames;
}

void NotifyPresentedFrame() noexcept { g_presented_frames.Notify(); }

void WaitForPresentedFrame(const volatile uint32_t* displayed, const volatile uint32_t* submitted,
                           uint32_t limit) noexcept try {
    const auto drained = [&] { return uint32_t(*submitted - *displayed) < limit; };
    if (drained()) return;
    TEMP_XBE_ZONE("Native presented frame wait");
    [[maybe_unused]] const guest_execution::Park parked;
    static std::atomic<bool> reported{false};
    if (g_presented_frames.WaitFor(drained, kPresentedFrameSlice) && !reported.exchange(true))
        LOGR("native present throttle: waited for a displayed frame instead of the delay loop");
} catch (...) {
    // An unavailable native wait leaves the original delay loop in charge.
}

void WaitAfterIdleFrame(const temp_recomp::MovieFrameWaitPass& pass, uint32_t result) noexcept try {
#ifdef _WIN32
    using Pass = temp_recomp::MovieFrameWaitPass;
    if (!pass.Ready(result,Pass::Clock::now())) return;
    static thread_local temp_recomp::FramePacingTimer<temp_recomp::Win32FrameTimerApi> timer;
    [[maybe_unused]] const guest_execution::Park parked;
    if (timer.Wait(Pass::Quantum)) {
        static thread_local bool reported = false;
        if (!reported) {
            reported = true;
            LOGR("native movie frame wait: original frame check found the next frame due later");
        }
    }
#else
    (void)pass;
    (void)result;
#endif
} catch (...) {
    // An unavailable native wait leaves the ordinary guest retry in charge.
}

// timers and DPCs

namespace {

using TimerQueue = temp_recomp::KernelTimerQueue<Thread>;
std::mutex g_timer_lock;
std::condition_variable g_timer_cv;
TimerQueue g_timers;
bool g_timer_thread = false;

std::mutex g_dpc_lock;
std::condition_variable g_dpc_cv;
temp_recomp::KernelDpcQueue g_dpcs;
bool g_dpc_thread = false;

}  // namespace

void RunDpcs(X86Context& ctx) {
    for (;;) {
        std::unique_lock lock(g_dpc_lock);
        g_dpc_cv.wait(lock, [] { return !g_dpcs.Empty(); });
#if defined(TEMP_RECOMP_GUEST_EXECUTION_TRACKING) && TEMP_RECOMP_GUEST_EXECUTION_TRACKING
        // Do not hold the queue lock while entering the guest domain.
        lock.unlock();
        [[maybe_unused]] const auto executing = guest_execution::Enter();
        lock.lock();
#endif
        const auto work = g_dpcs.Take();
        if (!work) {
            lock.unlock();
            continue;
        }
        const uint32_t routine = R32(work->address + 0x0C);  // KDPC.DeferredRoutine
        const uint32_t context = R32(work->address + 0x10);  // KDPC.DeferredContext
        G<uint8_t>(work->address + 2) = 0;  // Inserted
        lock.unlock();
        if (routine) CallGuest(ctx, routine, {work->address, context, work->arg1, work->arg2});
    }
}

void InitializeDpc(uint32_t dpc, uint32_t routine, uint32_t context) {
    [[maybe_unused]] const auto executing = guest_execution::Enter();
    std::lock_guard lock(g_dpc_lock);
    g_dpcs.Remove(dpc);
    std::memset(HostPtr(dpc), 0, 0x1C);
    W16(dpc, 19);  // DpcObject
    W32(dpc + 0x0C, routine);
    W32(dpc + 0x10, context);
}

bool InsertDpc(uint32_t dpc, uint32_t arg1, uint32_t arg2) {
    [[maybe_unused]] const auto executing = guest_execution::Enter();
    {
        std::lock_guard lock(g_dpc_lock);
        if (G<uint8_t>(dpc + 2)) return false;
        if (!g_dpc_thread) {
            StartHostThread("dpc", [](X86Context& ctx) { RunDpcs(ctx); });
            g_dpc_thread = true;
        }
        g_dpcs.Push({dpc, arg1, arg2});
        W32(dpc + 0x14, arg1);  // KDPC.SystemArgument1 and 2
        W32(dpc + 0x18, arg2);
        G<uint8_t>(dpc + 2) = 1;
    }
    g_dpc_cv.notify_one();
    return true;
}

bool RemoveDpc(uint32_t dpc) {
    [[maybe_unused]] const auto executing = guest_execution::Enter();
    std::lock_guard lock(g_dpc_lock);
    if (!g_dpcs.Remove(dpc)) return false;
    G<uint8_t>(dpc + 2) = 0;
    return true;
}

void QueueDpc(uint32_t dpc, uint32_t arg1, uint32_t arg2) {
    InsertDpc(dpc, arg1, arg2);
}

int64_t SetSystemTime100ns(int64_t new_time, void (*publish)()) {
    int64_t previous;
    {
        // Timer scheduling and expiry already take the timer lock before the
        // dispatcher lock. Publish the clock under both before notifying waiters.
        std::lock_guard timer(g_timer_lock);
        std::lock_guard dispatcher(g_dispatch);
        previous = temp_recomp::HostGuestClock::SetSystemTime(new_time);
        publish();
        const auto steady = std::chrono::steady_clock::now().time_since_epoch();
        const int64_t steady_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(steady).count();
        const int64_t system_time = Now100ns();
        g_timers.RescheduleAbsolute([=](int64_t due) {
            return temp_deadline_from_100ns(steady_ns, system_time, due);
        });
        ++g_clock_generation;
        g_dispatcher_waits.WakeAll();
    }
    g_absolute_delay_cv.notify_all();
    g_timer_cv.notify_one();
    return previous;
}

static void TimerLoop() {
    using namespace std::chrono;
    for (;;) {
        std::optional<TimerQueue::Action> retired;
        ThreadRef apc;
        std::unique_lock lock(g_timer_lock);
        const auto deadline = g_timers.NextDeadline();
        if (!deadline) {
            g_timer_cv.wait(lock);
            continue;
        }
        const auto due = steady_clock::time_point(nanoseconds(*deadline));
        if (due > steady_clock::now()) {
            g_timer_cv.wait_until(lock, due);
            continue;
        }
        const auto& action = g_timers.First();
        {
            std::lock_guard dispatcher(g_dispatch);
            SetSignal(*action.timer, 1);
            NotifyObject(*action.timer);
        }
        if (action.dpc) {
            const uint64_t time = Now100ns();
            QueueDpc(action.dpc, uint32_t(time), uint32_t(time >> 32));
        }
        if (action.apc_routine && (apc = action.apc_thread.lock())) {
            const uint64_t time = Now100ns();
            QueueApc(*apc, action.apc_routine, action.apc_context, uint32_t(time), uint32_t(time >> 32));
        }
        if (action.period_ms > 0) {
            g_timers.AdvanceFirst();
        } else {
            retired = g_timers.PopFirst();
        }
        // Retired timer or APC owners may acquire kernel locks on destruction.
        // Their scope outlives the timer lock.
    }
}

void SetTimer(ObjectRef timer, int64_t due, int32_t period_ms, uint32_t dpc, std::shared_ptr<Thread> apc_thread,
              uint32_t apc_routine, uint32_t apc_context) {
    TimerQueue::Action action{timer, period_ms, dpc, apc_thread, apc_routine, apc_context,
                              due};
    std::optional<TimerQueue::Action> retired;
    bool head_changed;
    {
        std::lock_guard lock(g_timer_lock);
        if (!g_timer_thread) {
            std::thread(TimerLoop).detach();
            g_timer_thread = true;
        }
        const auto previous = g_timers.NextDeadline();
        {
            std::lock_guard dispatcher(g_dispatch);
            SetSignal(*timer, 0);
        }
        retired = g_timers.Schedule(ToDeadline(due), std::move(action));
        head_changed = g_timers.NextDeadline() != previous;
    }
    if (head_changed) g_timer_cv.notify_one();
}

bool CancelTimer(Object& timer) {
    std::optional<TimerQueue::Action> retired;
    bool head_changed;
    {
        std::lock_guard lock(g_timer_lock);
        const auto previous = g_timers.NextDeadline();
        retired = g_timers.Cancel(timer);
        head_changed = g_timers.NextDeadline() != previous;
    }
    if (head_changed) g_timer_cv.notify_one();
    return retired.has_value();
}

}  // namespace kernel
