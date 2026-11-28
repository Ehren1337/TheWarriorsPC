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
// Guest report layout and ready-last order from the Xbox graphics binding.
#pragma once

#include "../../render/native_visibility_report.h"

namespace xdk {

// The producer supplies a validated, live 16-byte report target and a
// completed native result. Its write service retains the existing backing
// lease and any host-write admission used by that path.
template<class Write>
void WriteSourceVisibilityReport(uint32_t target, const gpu::VisibilityResult& result, Write write) {
    write(target, uint32_t(result.timestamp_ns));
    write(target + 4, uint32_t(result.timestamp_ns >> 32));
    write(target + 8, result.samples);
    write(target + 12, 0); // Publish readiness after all result data.
}

} // namespace xdk
