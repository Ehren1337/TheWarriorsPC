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
// Xbox compatibility entry points for the SDK render queue.
// The original queued guest-memory operations retain the bundled MIT terms.
#include "../render/native_render_queue.h"
#include "../runtime/guest_kernel_memory.h"
#include "../runtime/guest_memory.h"

#include <utility>

namespace gpu {
namespace {

temp_recomp::RenderQueueGuestMemory XboxQueueGuestMemory() noexcept {
    return {{&kernel::g_base, mem::VirtualFromPhysical}, mem::AllocSystem, mem::FreeSystem};
}

} // namespace

std::unique_ptr<Backend> CreateThreadedBackend(std::unique_ptr<Backend> inner,
    std::unique_ptr<PaletteSource> palettes, std::unique_ptr<ImageSource> images,
    std::unique_ptr<SurfaceSource> surfaces) {
    return ::gpu::CreateNativeRenderQueue(std::move(inner), std::move(palettes), std::move(images),
                                         std::move(surfaces), {}, XboxQueueGuestMemory());
}

std::unique_ptr<Backend> CreateThreadedBackendWithStreams(std::unique_ptr<Backend> inner,
    std::unique_ptr<PaletteSource> palettes, std::unique_ptr<ImageSource> images,
    std::unique_ptr<SurfaceSource> surfaces, std::unique_ptr<VertexStreamSource> streams) {
    return ::gpu::CreateNativeRenderQueue(std::move(inner), std::move(palettes), std::move(images),
                                         std::move(surfaces), std::move(streams), XboxQueueGuestMemory());
}

} // namespace gpu

