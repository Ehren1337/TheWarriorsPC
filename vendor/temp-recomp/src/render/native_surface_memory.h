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
// Carried forward from the projectâ€™s bundled runtime/gpu/surface_memory.h.
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
namespace temp_recomp {struct SurfaceMemoryView;}

namespace gpu {
// Borrowed CPU backing for a native render target. The producer keeps it alive
// through target retirement and outstanding readbacks,not merely queue capture.
struct SurfaceCpuBacking {
    uint8_t* data=nullptr;
    uint32_t bytes=0,pitch=0;
};
// Optional asset/runtime boundary. Identity is opaque to the renderer. Capture
// and Epoch may run on the rendering or late-readback caller thread: implementations
// must provide stable readable/writable memory and synchronize their own registry.
class SurfaceMemorySource {
public:
    virtual ~SurfaceMemorySource() = default;
    virtual temp_recomp::SurfaceMemoryView Capture(uint32_t identity, uint32_t width,
                                                  uint32_t height, bool depth) const = 0;
    virtual uint64_t Epoch(uint32_t identity) const = 0;
};
inline bool UseNativeSurfaceMemory(const char* value) {
    return !value || !std::strcmp(value, "1");
}
inline bool AllowNativeSurfaceMemory(bool selected, bool source_extension) {
    return selected && !source_extension;
}
} // namespace gpu
