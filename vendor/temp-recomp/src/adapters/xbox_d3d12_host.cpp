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
#include "xbox_d3d12_host.h"
#include "xbox_d3d12_guest_memory.h"
#include "xbox_vertex_assembly.h"
#include "../render/d3d12_backend.h"

#include "gpu/backend.h"

#include <utility>

namespace gpu {

std::unique_ptr<Backend> CreateBackend(
    std::unique_ptr<SamplerSource> sampler_source, std::unique_ptr<PipelineSource> pipeline_source,
    std::unique_ptr<SurfaceMemorySource> surface_memory, std::unique_ptr<SurfaceUploadSource> surface_upload,
    std::unique_ptr<SurfaceCopySource> surface_copy, std::unique_ptr<FragmentSource> fragment_source,
    std::unique_ptr<FixedVertexSource> fixed_vertex_source, std::unique_ptr<PixelSource> pixel_source) {
    static temp_recomp::XboxD3D12Host host;
    return CreateD3D12Backend({host, temp_recomp::XboxD3D12GuestMemory(), temp_recomp::XboxVertexBytes}, std::move(sampler_source), std::move(pipeline_source),
        std::move(surface_memory), std::move(surface_upload), std::move(surface_copy),
        std::move(fragment_source), std::move(fixed_vertex_source), std::move(pixel_source));
}

} // namespace gpu

