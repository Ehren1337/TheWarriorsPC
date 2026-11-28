#pragma once

// Moved from the bundled runtime/gpu/device_progress.h without changing its types or behavior.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <cstdint>
namespace gpu {
// Native queue completion tokens, not Xbox GPU timestamps or ring addresses.
struct DeviceProgress { uint64_t submitted=0,completed=0; bool busy=false; };
// A native GPU queue marker. Never interchange with source32-bit stamps or
// render-worker CPU publication tokens.
struct DeviceFence { uint64_t value=0; };
// Backend-owned ordered GPU work identity. It may be reserved before its native
// queue fence is bound;the identity itself never proves completion.
struct GpuWorkMarker {uint64_t value=0;};
}
