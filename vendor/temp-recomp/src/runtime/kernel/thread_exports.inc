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

// threads

KERNEL_EXPORT(255, PsCreateSystemThreadEx, 10) {
    uint32_t handle_out = a[0], stack = a[2], tls = a[3], id_out = a[4], start = a[5], context = a[6];
    bool suspended = a[7] & 0xFF;
    uint32_t system = a[9];
    return LaunchGuestThread(stack ? stack : 0x10000, tls, system, start, context, suspended, handle_out, id_out);
}

KERNEL_EXPORT(258, PsTerminateSystemThread, 1) { ExitThread(a[0]); }

KERNEL_EXPORT(224, NtResumeThread, 2) {
    ObjectRef o = FromHandle(a[0]);
    if (!o || o->type != ObjType::Thread) return kInvalidHandle;
    auto& t = static_cast<Thread&>(*o);
    if (a[1]) W32(a[1], uint32_t(t.suspend.load()));
    Resume(t);
    return kSuccess;
}

static ThreadRef ThreadAt(uint32_t kthread) {
    auto object = FromPointer(kthread);
    return object && object->type == ObjType::Thread
        ? std::static_pointer_cast<Thread>(std::move(object)) : nullptr;
}

KERNEL_EXPORT(231, NtSuspendThread, 2) {
    ObjectRef o = FromHandle(a[0]);
    if (!o || o->type != ObjType::Thread) return kInvalidHandle;
    uint32_t prev = Suspend(static_cast<Thread&>(*o));
    if (a[1]) W32(a[1], prev);
    return kSuccess;
}

KERNEL_EXPORT(152, KeSuspendThread, 1) {
    auto t = ThreadAt(a[0]);
    return t ? Suspend(*t) : 0;
}

uint32_t ResumeThreadFromAddress(uint32_t address) {
    auto thread = ThreadAt(address);
    if (!thread) return 0;
    const uint32_t previous = uint32_t(std::max(thread->suspend.load(), 0));
    Resume(*thread);
    return previous;
}

KERNEL_EXPORT(140, KeResumeThread, 1) { return ResumeThreadFromAddress(a[0]); }

KERNEL_EXPORT(238, NtYieldExecution, 0) {
    SuspendPoint();
    if (temp_recomp::GuestCpu::Enabled()) temp_recomp::GuestCpu::YieldTurn();
    else std::this_thread::yield();
    return kSuccess;
}

KERNEL_EXPORT(104, KeGetCurrentThread, 0) { return Current()->ethread; }

static uint8_t& CurrentInterruptLevel() {
    return G<uint8_t>(Current()->kpcr + 0x24);
}

KERNEL_FASTCALL(160, KfRaiseIrql) {
    return std::exchange(CurrentInterruptLevel(), uint8_t(ctx.ecx));
}

KERNEL_FASTCALL(161, KfLowerIrql) {
    CurrentInterruptLevel() = uint8_t(ctx.ecx);
    return 0;
}

KERNEL_EXPORT(129, KeRaiseIrqlToDpcLevel, 0) {
    return std::exchange(CurrentInterruptLevel(), uint8_t(2));
}

// On the Xbox's single CPU, the synchronization and dispatch levels are the same.
KERNEL_EXPORT(130, KeRaiseIrqlToSynchLevel, 0) {
    return kimpl_KeRaiseIrqlToDpcLevel(ctx, a);
}

KERNEL_EXPORT(103, KeGetCurrentIrql, 0) { return CurrentInterruptLevel(); }

KERNEL_EXPORT(254, PsCreateSystemThread, 5) {
    return LaunchGuestThread(0x10000, 0, 0, a[2], a[3], false, a[0], a[1]);
}

// user APCs run at the thread's next alertable wait
KERNEL_EXPORT(206, NtQueueApcThread, 5) {
    ObjectRef o = FromHandle(a[0]);
    if (!o || o->type != ObjType::Thread) return kInvalidHandle;
    QueueApc(static_cast<Thread&>(*o), a[1], a[2], a[3], a[4]);
    return kSuccess;
}

// Only the thread exports read or update this field after a thread is published.
// Keep the shared Thread layout so older SDK builds can link the same exports.
static_assert(std::atomic_ref<int>::required_alignment <= alignof(int));

static uint32_t SetThreadPriority(uint32_t kthread, int32_t value, int32_t absolute) {
    auto thread = ThreadAt(kthread);
    if (!thread) return 0;
    thread->cpu_priority.store(absolute, std::memory_order_relaxed);
    if (temp_recomp::GuestCpu::Enabled()) temp_recomp::GuestCpu::Refresh(thread.get());
    return uint32_t(std::atomic_ref(thread->priority).exchange(value, std::memory_order_relaxed));
}

KERNEL_EXPORT(148, KeSetPriorityThread, 2) { return SetThreadPriority(a[0], int32_t(a[1]), int32_t(a[1])); }

KERNEL_EXPORT(124, KeQueryBasePriorityThread, 1) {
    auto thread = ThreadAt(a[0]);
    return thread ? uint32_t(std::atomic_ref(thread->priority).load(std::memory_order_relaxed)) : 0;
}

KERNEL_EXPORT(143, KeSetBasePriorityThread, 2) {
    return SetThreadPriority(a[0], int32_t(a[1]), temp_recomp::GuestCpu::BasePriority(int32_t(a[1])));
}
