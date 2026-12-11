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
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "core/guest_execution_scope.h"
#include "core/log.h"
#include "guest_cpu.h"
#include "guest_dispatch.h"
#include "guest_kernel_memory.h"
#include "guest_memory.h"
#include "guest_worker_scope.h"
#include "kernel_object_services.h"
#include "kernel_status.h"
#include "kernel_thread.h"
#include "shutdown_state.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "guest_thread_stack.h"
#include "guest_stack_access.h"
#include "native_host_thread.h"

namespace kernel {

using temp_recomp::RunShutdownAwareEntry;

namespace {

thread_local ThreadRef t_current;
std::mutex g_threads_lock;
std::vector<ThreadRef> g_threads;
std::atomic<uint32_t> g_next_id{0x10};

// guest structures per thread
constexpr uint32_t kKpcrSize = 0x400;
constexpr uint32_t kEthreadSize = 0x200;
// Recompiled code nests host frames as deep as the guest's calls.
constexpr size_t kGuestHostStackBytes = 64u << 20;

void FreeGuestBlocks(Thread& thread) {
    if (thread.stack_top) mem::FreeStack(thread.stack_top);
    if (thread.kpcr) mem::FreeSystem(thread.kpcr);
    if (thread.ethread) mem::FreeSystem(thread.ethread);
}

struct ManagedThread final : Thread {
    ~ManagedThread() override {
        UnbindWeak(*this);
        FreeGuestBlocks(*this);
    }
};

struct PendingGuestThread final : Thread {
    // A successfully started guest keeps the ordinary strong kernel binding.
    bool owns_unpublished_blocks = true;
    ~PendingGuestThread() override {
        if (owns_unpublished_blocks) FreeGuestBlocks(*this);
    }
};

void SetupGuestBlocks(Thread& t, uint32_t stack_size, uint32_t tls_size) {
    const auto layout = temp_recomp::PlanGuestThreadStack(stack_size, tls_size);
    if (!layout) throw std::invalid_argument("Guest thread stack/TLS size overflow");
    stack_size = layout->stack_bytes;
    tls_size = layout->tls_bytes;
    const uint32_t stack_top = mem::AllocStack(layout->allocation_bytes);
    if (!stack_top) throw std::bad_alloc();
    uint32_t kpcr = 0, ethread = 0;
    try {
        kpcr = mem::AllocSystem(kKpcrSize, 64);
        if (!kpcr) throw std::bad_alloc();
        ethread = mem::AllocSystem(kEthreadSize, 64);
        if (!ethread) throw std::bad_alloc();
    } catch (...) {
        if (ethread) mem::FreeSystem(ethread);
        if (kpcr) mem::FreeSystem(kpcr);
        mem::FreeStack(stack_top);
        throw;
    }
    t.stack_top = stack_top;
    t.stack_size = stack_size;
    t.kpcr = kpcr;
    t.ethread = ethread;
    // TLS sits at the top of the stack: StackBase + tls_index * 4 must equal TlsData
    t.tls = t.stack_top - tls_size;
    uint32_t k = t.kpcr;
    W32(k + 0x00, 0xFFFFFFFF);                  // NtTib.ExceptionList
    W32(k + 0x04, t.stack_top);                 // NtTib.StackBase
    W32(k + 0x08, t.stack_top - stack_size);    // NtTib.StackLimit
    W32(k + 0x18, k);                           // NtTib.Self
    W32(k + 0x1C, k);                           // SelfPcr
    W32(k + 0x20, k + 0x28);                    // Prcb
    G<uint8_t>(k + 0x24) = 0;                   // Irql
    W32(k + 0x28, t.ethread);                   // PrcbData.CurrentThread
    uint32_t e = t.ethread;
    G<uint8_t>(e + 0) = 6;                      // dispatcher type ThreadObject
    G<uint8_t>(e + 2) = uint8_t(kEthreadSize / 4);  // Header.Size in dwords
    W32(e + 0x1C, t.stack_top);                 // KTHREAD.StackBase
    W32(e + 0x20, t.stack_top - stack_size);    // KTHREAD.StackLimit
    W32(e + 0x28, t.tls);                       // KTHREAD.TlsData
    W32(e + 0x12C, t.id);                       // ETHREAD.UniqueThread
}

void InitContext(Thread& t, X86Context& ctx) {
    std::memset(&ctx, 0, sizeof(ctx));
    ctx.esp = (t.tls & ~15u) - 16;
    ctx.fs_base = t.kpcr;
    ctx.fcw = 0x27F;  // x87 53 bit precision, exceptions masked
    ctx.mxcsr = 0x1F80;  // SSE exceptions masked, round to nearest
    ctx.thread_handle = 0;
    t.ctx = &ctx;
}

void Register(const ThreadRef& t) {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    g_threads.push_back(t);
}

void Unregister(Thread* t) {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    g_threads.erase(std::remove_if(g_threads.begin(), g_threads.end(), [t](const ThreadRef& r) { return r.get() == t; }),
                    g_threads.end());
}

void MarkExited(Thread& t, uint32_t code) {
    t.exit_code = code;
    std::lock_guard<std::mutex> lock(DispatchLock());
    SetSignal(t, 1);
    SignalChanged(t);
}

void FinishGuestThread(PendingGuestThread& thread, uint32_t code) {
    // Removing the thread also waits for any live stack dump to finish.
    // Keep its dispatcher object and address fields available to waiters.
    Unregister(&thread);
    thread.ctx = nullptr;
    mem::FreeStack(thread.stack_top);
    MarkExited(thread, code);
}

}  // namespace

void NameHostThread(const char* name) {
#ifdef _WIN32
    wchar_t w[64];
    size_t i = 0;
    for (; name[i] && i < 63; i++) w[i] = wchar_t(name[i]);
    w[i] = 0;
    using Fn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static Fn set = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (set) set(GetCurrentThread(), w);
#else
    pthread_setname_np(pthread_self(), name);
#endif
}

Thread* Current() { return t_current.get(); }

GuestStackRange GetOwnedGuestStack(const X86Context& ctx, const uint8_t* base) noexcept {
    const auto* thread = Current();
    if (!thread || thread->ctx != &ctx || thread->kpcr != ctx.fs_base ||
        thread->stack_top < thread->stack_size || base != mem::Base())
        return {};
    return {thread->stack_top - thread->stack_size, thread->tls};
}
ThreadRef CurrentRef() { return t_current; }
X86Context& CurrentContext() { return *t_current->ctx; }

std::vector<ThreadRef> Threads() {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    return g_threads;
}

void LogGuestThreads(int words) {
    // The context and its guest stack remain live until unregistration.
    std::lock_guard lock(g_threads_lock);
    for (const auto& thread : g_threads) {
        if (!thread->ctx) continue;
        LOGI("thread %X", thread->id);
        LogGuestStack(*thread->ctx, words);
    }
}

uint32_t LaunchGuestThread(uint32_t stack_size, uint32_t tls_size, uint32_t system_routine, uint32_t start_routine,
                           uint32_t start_context, bool suspended, uint32_t handle_out, uint32_t id_out) {
    std::shared_ptr<PendingGuestThread> t;
    uint32_t handle = 0;
    bool registered = false;
    uint32_t status = kNoMemory;
    try {
        t = std::make_shared<PendingGuestThread>();
        t->id = g_next_id.fetch_add(4);
        SetupGuestBlocks(*t, stack_size, tls_size);
        Bind(t, t->ethread);
        if (suspended) t->suspend = 1;
        if (handle_out) handle = NewHandle(t);
        Register(t);
        registered = true;

        auto entry = [pending = t, system_routine, start_routine, start_context]() mutable {
            auto* t = pending.get();
            t_current = std::move(pending);
            char name[32];
            std::snprintf(name, sizeof(name), "guest %X", t->id);
            NameHostThread(name);
            X86Context ctx;
            {
                std::lock_guard lock(g_threads_lock);
                InitContext(*t, ctx);
            }
            {
                std::unique_lock<std::mutex> lock(t->apc_lock);
                t->resume_cv.wait(lock, [&] { return t->suspend.load() <= 0; });
            }
            LOGI("thread %X starts at %08X (%08X, %08X)", t->id, system_routine ? system_routine : start_routine,
                 start_routine, start_context);
            const uint32_t code = RunShutdownAwareEntry([&]() -> uint32_t {
                struct Processor {
                    explicit Processor(Thread& t) {
                        if (temp_recomp::GuestCpu::Enabled())
                            temp_recomp::GuestCpu::Join(&t, t.cpu_priority, t.suspend);
                    }
                    ~Processor() { temp_recomp::GuestCpu::Leave(); }
                } const processor(*t);
                const temp_recomp::GuestWorkerScope worker(start_routine, start_context);
                if (system_routine)
                    return CallGuest(ctx, system_routine, {start_routine, start_context});
                return CallGuest(ctx, start_routine, {start_context});
            });
            LOGI("thread %X returned %08X", t->id, code);
            FinishGuestThread(*t, code);
            t_current.reset();
        };

        // The existing suspension lock gates guest entry until publication.
        std::unique_lock<std::mutex> publish(t->apc_lock);
        if (temp_recomp::SpawnNativeHostThread(std::move(entry), kGuestHostStackBytes)) {
            t->owns_unpublished_blocks = false;
            if (handle_out) W32(handle_out, handle);
            if (id_out) W32(id_out, t->id);
            return kSuccess;
        }
    } catch (const std::invalid_argument&) {
        status = kInvalidParameter;
    } catch (const std::bad_alloc&) {
        status = kNoMemory;
    }
    if (registered) Unregister(t.get());
    if (handle) CloseHandle(handle);
    if (t && t->guest) UnbindStrong(*t);
    return status;
}

void StartHostThread(const char* name, std::function<void(X86Context&)> fn) {
    auto t = std::make_shared<Thread>();
    t->id = g_next_id.fetch_add(4);
    SetupGuestBlocks(*t, 0x20000, 0x100);
    Bind(t, t->ethread);
    std::string n = name;
    (void)temp_recomp::SpawnNativeHostThread([t, fn, n] {
        t_current = t;
        NameHostThread(n.c_str());
        X86Context ctx;
        InitContext(*t, ctx);
        RunShutdownAwareEntry([&]{fn(ctx);});
        t_current.reset();
    }, kGuestHostStackBytes);
}

std::shared_future<void> StartManagedHostThread(const char* name, std::function<void(X86Context&)> fn) {
    auto t = std::make_shared<ManagedThread>();
    t->id = g_next_id.fetch_add(4);
    SetupGuestBlocks(*t, 0x20000, 0x100);
    BindWeak(t, t->ethread);
    auto finished = std::make_shared<std::promise<void>>();
    auto result = finished->get_future().share();
    std::string n = name;
    if (!temp_recomp::SpawnNativeHostThread([t, fn=std::move(fn), n=std::move(n), finished]() mutable {
        std::exception_ptr error;
        try {
            t_current = t;
            NameHostThread(n.c_str());
            X86Context ctx;
            InitContext(*t, ctx);
            RunShutdownAwareEntry([&]{fn(ctx);});
        } catch (...) {
            error = std::current_exception();
        }
        t->ctx = nullptr;
        MarkExited(*t, error ? 0xC0000001u : 0);
        t_current.reset();
        t.reset(); // Real handles may retain the signaled object and its storage.
        if (error) finished->set_exception(error);
        else finished->set_value();
    }, kGuestHostStackBytes)) throw std::runtime_error("Native managed guest-context thread creation failed");
    return result;
}

void ExitThread(uint32_t code) {
    temp_recomp::GuestWorkerScope::BeforeThreadExit();
    temp_recomp::GuestCpu::Leave();
    Thread* t = Current();
    if (t) {
        LOGI("thread %X exits with %08X", t->id, code);
        if (auto* guest = dynamic_cast<PendingGuestThread*>(t)) {
            FinishGuestThread(*guest, code);
        } else {
            MarkExited(*t, code);
            Unregister(t);
        }
    }
    t_current.reset();
    guest_execution::BeforeThreadExit();
#ifdef _WIN32
    ::ExitThread(code);
#else
    pthread_exit(nullptr);
#endif
}

void Resume(Thread& t) {
    std::lock_guard<std::mutex> lock(t.apc_lock);
    if (t.suspend > 0) t.suspend--;
    if (temp_recomp::GuestCpu::Enabled()) temp_recomp::GuestCpu::Refresh(&t);
    t.resume_cv.notify_all();
}

uint32_t Suspend(Thread& t) {
    uint32_t prev = uint32_t(t.suspend++);
    if (temp_recomp::GuestCpu::Enabled()) temp_recomp::GuestCpu::Refresh(&t);
    if (&t == Current()) SuspendPoint();
    return prev;
}

void SuspendPoint() {
    Thread* t = Current();
    if (!t || t->suspend.load() <= 0) return;
    std::unique_lock<std::mutex> lock(t->apc_lock);
    [[maybe_unused]] const guest_execution::Park parked;
    t->resume_cv.wait(lock, [&] { return t->suspend.load() <= 0; });
}

void QueueApc(Thread& t, uint32_t routine, uint32_t a1, uint32_t a2, uint32_t a3) {
    {
        std::lock_guard<std::mutex> lock(t.apc_lock);
        t.apcs.push_back({routine, a1, a2, a3});
    }
    NotifyApc(t);
}

bool RunApcs(Thread& t) {
    bool ran = false;
    for (;;) {
        std::array<uint32_t, 4> a;
        {
            std::lock_guard<std::mutex> lock(t.apc_lock);
            if (t.apcs.empty()) break;
            a = t.apcs.front();
            t.apcs.pop_front();
        }
        CallGuest(*t.ctx, a[0], {a[1], a[2], a[3]});
        ran = true;
    }
    return ran;
}

}  // namespace kernel
