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
// Draw-state projection preserved from the project's bundled renderer.
#pragma once

#include "d3d12_draw_pipeline.h"
#include "d3d12_pipeline_elements.h"
#include "d3d12_render_target_view.h"

#include <cmath>
#include <cstring>

namespace temp_recomp {

struct D3D12DrawPipelineTargets {
    DXGI_FORMAT color_format = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT depth_storage = DXGI_FORMAT_UNKNOWN;
    uint32_t depth_width = 0;
    uint32_t depth_guest_width = 0;
    bool has_color = false;
    bool has_depth = false;
};

inline bool HasScaledLineBlend(const gpu::PipelineState& p) noexcept {
    using gpu::BlendFactor;
    return p.blend_enabled && p.source_color == BlendFactor::Zero &&
           p.dest_color == BlendFactor::Zero && p.source_alpha == BlendFactor::Zero &&
           p.dest_alpha == BlendFactor::Zero;
}

inline void BuildD3D12DrawPipelineKey(const gpu::PipelineState& p, const gpu::Assembled& a,
                                      uint64_t vertex_shader, uint64_t pixel_shader,
                                      const D3D12DrawPipelineTargets& targets,
                                      bool scaled_line, bool f24_integer_position,
                                      D3D12DrawPipelineKey& k) {
    using gpu::CompareFunction;
    using gpu::StencilOperation;
    constexpr float depth24_max = 16777215.0f;

    // The pipeline map hashes the entire representation, including padding.
    std::memset(&k, 0, sizeof(k));
    k.vs = vertex_shader;
    k.ps = pixel_shader;
    k.regs = a.native_fetch ? 0 : a.regs;
    PackPipelineVertexElements(k.elements, uint16_t(k.regs), a.elements);
    k.topo = uint32_t(a.topology);
    k.scaled_line = scaled_line;
    k.has_rt = targets.has_color;
    k.rtfmt = targets.has_color ? targets.color_format : DXGI_FORMAT_UNKNOWN;
    k.dsv_format = targets.has_depth ? DepthView(targets.depth_storage) : DXGI_FORMAT_UNKNOWN;
    if (k.dsv_format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT && p.depth_enabled && f24_integer_position)
        k.elements[0] = (k.elements[0] & ~255u) | DXGI_FORMAT_R32G32B32A32_UINT;

    k.blend = p.blend_enabled != 0;
    if (k.blend) {
        k.src = gpu::PackBlendFactors(p.source_color, p.source_alpha);
        k.dst = gpu::PackBlendFactors(p.dest_color, p.dest_alpha);
        k.op = uint32_t(p.blend_operation);
    }
    k.wmask = p.color_write_mask & 15;

    k.zen = targets.has_depth && p.depth_enabled;
    k.zwrite = k.zen && p.depth_write;
    k.zfunc = uint32_t(k.zen ? p.depth_compare : CompareFunction::Always);
    k.sten = targets.has_depth && p.stencil_enabled && StencilSample(targets.depth_storage) != DXGI_FORMAT_UNKNOWN;
    k.sfunc = uint32_t(k.sten ? p.stencil_compare : CompareFunction::Always);
    k.sfail = uint32_t(k.sten ? p.stencil_fail : StencilOperation::Zero);
    k.szfail = uint32_t(k.sten ? p.stencil_depth_fail : StencilOperation::Zero);
    k.spass = uint32_t(k.sten ? p.stencil_pass : StencilOperation::Zero);
    if (k.sten) {
        k.smask = p.stencil_read_mask & 255;
        k.swmask = p.stencil_write_mask & 255;
    }
    if (targets.has_depth && a.topology == gpu::Topology::Triangles && p.depth_bias_enabled &&
        k.dsv_format != DXGI_FORMAT_D32_FLOAT_S8X24_UINT) {
        k.zbias = int32_t(std::lround(p.depth_bias * depth24_max / p.depth_range));
        k.zslope = p.slope_bias * (float(targets.depth_width) / targets.depth_guest_width);
    }

    k.cull = p.cull != gpu::CullMode::None && a.topology == gpu::Topology::Triangles;
    k.ccw = p.cull == gpu::CullMode::Clockwise;
    k.fill = uint32_t(p.fill);
}

} // namespace temp_recomp
