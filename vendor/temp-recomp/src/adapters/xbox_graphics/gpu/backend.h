#pragma once
#include "../../../../src/render/native_graphics_backend.h"
#include "vertex_layout.h"

namespace gpu {

// Xbox host factory. With no adapters, the source may provide native state directly.
std::unique_ptr<Backend> CreateBackend(std::unique_ptr<SamplerSource> sampler_source = {},
                                       std::unique_ptr<PipelineSource> pipeline_source = {},
                                       std::unique_ptr<SurfaceMemorySource> surface_memory = {},
                                       std::unique_ptr<SurfaceUploadSource> surface_upload = {},
                                       std::unique_ptr<SurfaceCopySource> surface_copy = {},
                                       std::unique_ptr<FragmentSource> fragment_source = {},
                                       std::unique_ptr<FixedVertexSource> fixed_vertex_source = {},
                                       std::unique_ptr<PixelSource> pixel_source = {});

} // namespace gpu
