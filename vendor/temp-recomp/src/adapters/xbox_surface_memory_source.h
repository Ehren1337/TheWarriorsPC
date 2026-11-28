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
// Carried forward from the project's bundled runtime/xdk/surface_memory_source.h.
#pragma once
#include "../render/native_surface_memory.h"
#include "../render/surface_rows.h"
#include "../render/xbox_texture_bridge.h"
#include "../runtime/guest_kernel_memory.h"

namespace xdk {
class NativeSurfaceMemorySource final : public gpu::SurfaceMemorySource {
public:
    temp_recomp::SurfaceMemoryView Capture(uint32_t identity, uint32_t width,
                                          uint32_t height, bool depth) const override {
        // Preserve the exact reference mirror extent, including depth's 32-bit
        // backing convention. This adapter does not change source allocation rules.
        const uint32_t pitch = depth ? width * 4 : (width * 4 + 63) & ~63u;
        return {{static_cast<uint8_t*>(kernel::HostPtr(identity)), size_t(pitch) * height}, pitch};
    }
    uint64_t Epoch(uint32_t identity) const override { return gpu::DirtyEpoch(identity); }
};
// Normal native PC rendering receives backing spans at the producer boundary.
// Keep dirty tracking,but a missed capture must never remap source memory here.
class NativeSurfaceEpochSource final:public gpu::SurfaceMemorySource {
public:
    temp_recomp::SurfaceMemoryView Capture(uint32_t,uint32_t,uint32_t,bool)const override{
        throw std::logic_error("Native PC surface CPU backing was not captured");
    }
    uint64_t Epoch(uint32_t identity)const override{return gpu::DirtyEpoch(identity);}
};
} // namespace xdk
