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

// CriticalSection's owner ID is read by contenders as well as by the owner.
// The existing LockCount operations and dispatcher event order acquisition;
// atomic owner updates prevent those concurrent ownership tests from racing.
static uint32_t* CriticalOwner(uint32_t cs) {
    return &G<uint32_t>(cs + 0x18);
}

KERNEL_EXPORT(291, RtlInitializeCriticalSection, 1) {
    uint32_t cs = a[0];
    G<uint8_t>(cs) = 1;  // SynchronizationEvent
    G<uint8_t>(cs + 1) = 0;
    G<uint8_t>(cs + 2) = 4;  // Header.Size in dwords
    G<uint8_t>(cs + 3) = 0;
    W32(cs + 4, 0);
    W32(cs + 8, cs + 8);  // empty WaitListHead
    W32(cs + 12, cs + 8);
    W32(cs + 0x10, 0xFFFFFFFF);  // LockCount
    W32(cs + 0x14, 0);           // RecursionCount
    __atomic_store_n(CriticalOwner(cs), 0u, __ATOMIC_RELAXED);           // OwningThread
    return 0;
}

KERNEL_EXPORT(277, RtlEnterCriticalSection, 1) {
    uint32_t cs = a[0];
    uint32_t me = Current()->ethread;
    auto* lock_count = reinterpret_cast<int32_t*>(HostPtr(cs + 0x10));
    if (__atomic_add_fetch(lock_count, 1, __ATOMIC_SEQ_CST) == 0) {
        __atomic_store_n(CriticalOwner(cs), me, __ATOMIC_RELAXED);
        W32(cs + 0x14, 1);
        return 0;
    }
    if (__atomic_load_n(CriticalOwner(cs), __ATOMIC_RELAXED) == me) {
        W32(cs + 0x14, R32(cs + 0x14) + 1);
        return 0;
    }
    ObjectRef ev = FromPointer(cs);
    WaitOne(ev, INT64_MAX, false);
    __atomic_store_n(CriticalOwner(cs), me, __ATOMIC_RELAXED);
    W32(cs + 0x14, 1);
    return 0;
}

static uint32_t LeaveCriticalSection(uint32_t cs,bool notify) {
    auto* lock_count = reinterpret_cast<int32_t*>(HostPtr(cs + 0x10));
    uint32_t rec = R32(cs + 0x14) - 1;
    W32(cs + 0x14, rec);
    if (rec) {
        __atomic_sub_fetch(lock_count, 1, __ATOMIC_SEQ_CST);
        return 0;
    }
    __atomic_store_n(CriticalOwner(cs), 0u, __ATOMIC_RELAXED);
    if (__atomic_sub_fetch(lock_count, 1, __ATOMIC_SEQ_CST) >= 0) SetEvent(*FromPointer(cs));
    if(notify)NotifyQueueCriticalProgress(cs);
    return 0;
}
KERNEL_EXPORT(294, RtlLeaveCriticalSection, 1) {
    const uint32_t critical=a[0];const auto result=LeaveCriticalSection(critical,true);
    TryIdleQueueWait(ctx,critical);
    return result;
}

static uint32_t TryEnterCriticalSection(uint32_t cs) {
    uint32_t me = Current()->ethread;
    int32_t idle = -1;  // LockCount of a free section
    if (__atomic_compare_exchange_n(reinterpret_cast<int32_t*>(HostPtr(cs + 0x10)), &idle, 0, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        __atomic_store_n(CriticalOwner(cs), me, __ATOMIC_RELAXED);
        W32(cs + 0x14, 1);
        return 1;
    }
    if (__atomic_load_n(CriticalOwner(cs), __ATOMIC_RELAXED) != me) return 0;
    __atomic_add_fetch(reinterpret_cast<int32_t*>(HostPtr(cs + 0x10)), 1, __ATOMIC_SEQ_CST);
    W32(cs + 0x14, R32(cs + 0x14) + 1);
    return 1;
}

KERNEL_EXPORT(306, RtlTryEnterCriticalSection, 1) {return TryEnterCriticalSection(a[0]);}
bool QueuePollTryEnter(uint32_t cs){return TryEnterCriticalSection(cs)!=0;}
void QueuePollLeave(uint32_t cs){(void)LeaveCriticalSection(cs,false);}

// critical regions only hold off kernel APCs, which the host has none of
KERNEL_EXPORT(278, RtlEnterCriticalSectionAndRegion, 1) { return kimpl_RtlEnterCriticalSection(ctx, a); }
KERNEL_EXPORT(295, RtlLeaveCriticalSectionAndRegion, 1) { return kimpl_RtlLeaveCriticalSection(ctx, a); }
