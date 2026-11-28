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
// The host adapter owns the dispatcher mutex, clock and guest publication.
namespace {
using DispatcherWaiter = temp_recomp::KernelWaitRegistration;
temp_recomp::KernelWaitRegistry g_dispatcher_waits;
thread_local std::condition_variable g_thread_wait_cv;

bool NativeWaitsEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("TEMP_RECOMP_NATIVE_WAITS");
        return !value || std::strcmp(value, "1") == 0;
    }();
    return enabled;
}

void NotifyObject(Object& object) {
    if (!NativeWaitsEnabled()) g_cv.notify_all();
    g_dispatcher_waits.NotifyObject(object, SetSignal);
}

void NotifyDispatcherAll() {
    g_cv.notify_all();
    g_dispatcher_waits.NotifyAll(SetSignal);
}
} // namespace

void NotifyApc(Thread& thread) {
    // QueueApc releases apc_lock first: WaitFor takes dispatcher then apc_lock.
    std::lock_guard<std::mutex> lock(g_dispatch);
    g_cv.notify_all();
    if (thread.dispatcher_wait) thread.dispatcher_wait->notify_one();
}
