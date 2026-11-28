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
// Debug stack queries from the project's bundled XboxXBERecomp kernel/rtl.cpp.
#include "../kernel_exports.h"

namespace kernel {

// no frame walking for the guest: empty traces
KERNEL_EXPORT(288, RtlGetCallersAddress, 2) {
    if (a[0]) W32(a[0], 0);
    if (a[1]) W32(a[1], 0);
    return 0;
}
KERNEL_EXPORT(266, RtlCaptureStackBackTrace, 4) {
    if (a[3]) W32(a[3], 0);
    return 0;
}
KERNEL_EXPORT(319, RtlWalkFrameChain, 3) { return 0; }

}  // namespace kernel
