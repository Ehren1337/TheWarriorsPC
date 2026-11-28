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

#include "d3d12_guest_memory.h"
#include "native_graphics_backend.h"

namespace temp_recomp {

// Compatibility addresses and scratch storage for queued guest inputs.
// Providers outlive the queue, and scratch is released after the consumer joins.
struct RenderQueueGuestMemory {
    D3D12GuestMemory addresses;
    uint32_t (*allocate_scratch)(uint32_t size, uint32_t alignment) = nullptr;
    void (*release_scratch)(uint32_t address) = nullptr;

    uint32_t AllocateScratch(uint32_t size, uint32_t alignment) const {
        if (!allocate_scratch) throw std::logic_error("Render queue guest scratch is unavailable");
        return allocate_scratch(size, alignment);
    }
};

} // namespace temp_recomp

namespace gpu {

// Native inputs can use host views and leave the guest services empty.
std::unique_ptr<Backend> CreateNativeRenderQueue(
    std::unique_ptr<Backend> inner,
    std::unique_ptr<PaletteSource> palettes = {},
    std::unique_ptr<ImageSource> images = {},
    std::unique_ptr<SurfaceSource> surfaces = {},
    std::unique_ptr<VertexStreamSource> streams = {},
    temp_recomp::RenderQueueGuestMemory guest_memory = {});

} // namespace gpu

