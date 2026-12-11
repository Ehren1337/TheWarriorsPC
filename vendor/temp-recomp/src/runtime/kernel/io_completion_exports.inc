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

// ReadFileEx/WriteFileEx supply their completion routine as ApcContext.
// Dispatch only when the existing initiating-thread APC queue delivers it.
KERNEL_EXPORT(232, NtUserIoApcDispatcher, 3) {
    const uint32_t routine=a[0],iosb=a[1];
    if(!routine||!iosb)throw std::invalid_argument("Invalid user I/O APC callback/status block");
    const uint32_t status=R32(iosb),information=R32(iosb+4);
    const uint32_t error=int32_t(status)<0?NtStatusToDosError(status):0;
    // Warning completions retain partial bytes; failures do not publish a count.
    const uint32_t bytes=(status>>30)==3?0:information;
    if(error)LOGI("user I/O APC: status %08X error %u routine %08X",status,error,routine);
    const uint32_t publication=StreamCompletionKey(routine,iosb);
    CallGuest(ctx,routine,{error,bytes,iosb});
    NotifyStreamCompletion(publication); // Only after the real callback returned.
    return 0; // void export; the caller does not consume a result
}

KERNEL_EXPORT(301, RtlNtStatusToDosError, 1) {
    return NtStatusToDosError(a[0]);
}

bool NativeSemaphoreCallbackServicesOriginal() {
    return NativeSemaphoreReleaseExportOriginal() && ExportMatches(301, kentry_RtlNtStatusToDosError);
}
