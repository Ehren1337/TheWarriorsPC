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
#include "native_vertex_memory.h"

#include <memory>

namespace temp_recomp {
class D3D12Host;
}

namespace gpu {

class Backend;
class FixedVertexSource;
class FragmentSource;
class PipelineSource;
class PixelSource;
class SamplerSource;
class SurfaceCopySource;
class SurfaceMemorySource;
class SurfaceUploadSource;

struct D3D12BackendServices {
    temp_recomp::D3D12Host& host;
    temp_recomp::D3D12GuestMemory guest_memory{};
    VertexMemoryResolver vertex_memory = nullptr;
};

// The supplied services outlive the backend and its queued work.
std::unique_ptr<Backend> CreateD3D12Backend(
    D3D12BackendServices services,
    std::unique_ptr<SamplerSource> sampler_source,
    std::unique_ptr<PipelineSource> pipeline_source,
    std::unique_ptr<SurfaceMemorySource> surface_memory,
    std::unique_ptr<SurfaceUploadSource> surface_upload,
    std::unique_ptr<SurfaceCopySource> surface_copy,
    std::unique_ptr<FragmentSource> fragment_source,
    std::unique_ptr<FixedVertexSource> fixed_vertex_source,
    std::unique_ptr<PixelSource> pixel_source);

} // namespace gpu

