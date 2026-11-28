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
#pragma once

#include "kernel_object.h"
#include <functional>
#include <mutex>
#include <vector>

struct X86Context;

namespace kernel {

// objects
uint32_t NewHandle(ObjectRef obj);
ObjectRef FromHandle(uint32_t handle);
bool CloseHandle(uint32_t handle);
uint32_t DuplicateHandle(uint32_t handle);
ObjectRef FromPointer(uint32_t guest);  // dispatcher object in guest memory, created on first use
void Bind(ObjectRef obj, uint32_t guest);
// Guest kernel references own objects independently of handles and lookup temporaries.
void ReferenceGuestObject(ObjectRef obj);
void DereferenceGuestObject(uint32_t guest);
// Host-owned objects retain their guest storage; the registry does not own them.
void BindWeak(ObjectRef obj, uint32_t guest);
void UnbindWeak(const Object& obj);
void UnbindStrong(const Object& obj);
ObjectRef FindNamed(std::string name);
uint32_t CreateNamedHandle(std::string name, ObjType type, uint32_t attributes,
                           const std::function<ObjectRef()>& create, uint32_t& handle);
void MakeTemporaryObject(uint32_t guest);

// dispatcher
std::mutex& DispatchLock();
void SignalChanged();  // wakes every waiter, caller holds the lock
void SignalChanged(Object& object);  // object-specific notification, caller holds the lock
struct Thread;
void NotifyApc(Thread& thread);  // acquires dispatcher lock; caller releases apc_lock first
void SetSignal(Object& o, int32_t v);

uint32_t Wait(const std::vector<ObjectRef>& objs, bool wait_all, int64_t timeout_100ns, bool alertable);
uint32_t WaitOne(const ObjectRef& obj, int64_t timeout_100ns, bool alertable);
int32_t SetEvent(Object& o);
int32_t ResetEvent(Object& o);
int32_t PulseEvent(Object& o);
int32_t ReleaseSemaphore(Object& o, int32_t count, uint32_t& status);
// Native callers receive the same locked transition, including waiter effects.
struct SemaphoreReleaseObservation {
    int32_t before=0,after_signal=0,after_notification=0,limit=0,previous=0;
    bool notified=false;
};
int32_t ReleaseSemaphoreObserved(Object& o, int32_t count, uint32_t& status, SemaphoreReleaseObservation& observation);
int32_t ReleaseMutant(Object& o, uint32_t& status);
int64_t Now100ns();                           // system time, 100 ns since 1601
int64_t ToDeadline(int64_t due_100ns);        // relative or absolute to a steady clock deadline in ns
int64_t SetSystemTime100ns(int64_t new_time, void (*publish)());
bool WaitAbsoluteDelay(int64_t due_100ns, bool alertable);  // true when due, false after a wake
void QueueDpc(uint32_t dpc, uint32_t arg1, uint32_t arg2);
void InitializeDpc(uint32_t dpc, uint32_t routine, uint32_t context);
bool InsertDpc(uint32_t dpc, uint32_t arg1, uint32_t arg2);
bool RemoveDpc(uint32_t dpc);
struct Thread;
// apc_routine runs on apc_thread with (apc_context, due low, due high) each time the timer fires
void SetTimer(ObjectRef timer, int64_t due, int32_t period_ms, uint32_t dpc, std::shared_ptr<Thread> apc_thread = nullptr,
              uint32_t apc_routine = 0, uint32_t apc_context = 0);
bool CancelTimer(Object& timer);

// Clear and reserve the next real notification-event signal atomically.
uint32_t WaitForNextEvent(const ObjectRef& event);

void RunDpcs(X86Context& ctx);

}  // namespace kernel
