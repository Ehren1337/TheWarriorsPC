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
// Carried forward from runtime/xdk/pipeline_state.h.
#pragma once
#include "../../render/native_graphics_backend.h"
#include "../../render/native_pipeline_cache.h"
#include <bit>

namespace xdk {
using PipelineKey = std::array<uint32_t,21>;
inline PipelineKey ReadPipelineKey(const gpu::State& s) {
    const auto& c = s.controls;
    return {c.blend_enable,c.blend_source,c.blend_destination,c.blend_operation,c.color_write_mask,
        s.rs[gpu::kRsZEnable],c.depth_write,c.depth_function,s.rs[gpu::kRsStencilEnable],c.stencil_function,
        c.stencil_read_mask,c.stencil_write_mask,s.rs[gpu::kRsStencilFail],c.stencil_depth_fail,c.stencil_pass,
        s.rs[gpu::kRsCullMode],s.rs[gpu::kRsFillMode],c.solid_offset_enable,c.depth_offset,c.slope_scale,
        std::bit_cast<uint32_t>(s.zscale)};
}
inline gpu::BlendFactor DecodeBlend(uint32_t v, bool alpha) {
    using B = gpu::BlendFactor;
    switch(v) {
    case 0:return B::Zero; case 1:return B::One;
    case 0x300:return alpha?B::SourceAlpha:B::SourceColor;
    case 0x301:return alpha?B::InvSourceAlpha:B::InvSourceColor;
    case 0x302:return B::SourceAlpha; case 0x303:return B::InvSourceAlpha;
    case 0x304:return B::DestAlpha; case 0x305:return B::InvDestAlpha;
    case 0x306:return alpha?B::DestAlpha:B::DestColor;
    case 0x307:return alpha?B::InvDestAlpha:B::InvDestColor;
    case 0x308:return B::SourceAlphaSaturate;
    case 0x8001:case 0x8003:return B::Constant;
    case 0x8002:case 0x8004:return B::InvConstant;
    default:return B::One;
    }
}
inline gpu::CompareFunction DecodeCompare(uint32_t v) {
    return gpu::CompareFunction(v>=0x200 && v<=0x207 ? v-0x200 : 7);
}
inline gpu::StencilOperation DecodeStencil(uint32_t v) {
    using O = gpu::StencilOperation;
    switch(v) {
    case 0:return O::Zero;case 0x1E01:return O::Replace;
    case 0x1E02:return O::IncrementClamp;case 0x1E03:return O::DecrementClamp;
    case 0x150A:return O::Invert;case 0x8507:return O::IncrementWrap;case 0x8508:return O::DecrementWrap;
    default:return O::Keep;
    }
}
inline gpu::PipelineState DecodePipeline(const PipelineKey& k) {
    gpu::PipelineState p;
    p.blend_enabled=k[0]!=0;
    p.source_color=DecodeBlend(k[1],false);p.source_alpha=DecodeBlend(k[1],true);
    p.dest_color=DecodeBlend(k[2],false);p.dest_alpha=DecodeBlend(k[2],true);
    switch(k[3]) {
    case 0x800A:p.blend_operation=gpu::BlendOperation::Subtract;break;
    case 0x800B:p.blend_operation=gpu::BlendOperation::ReverseSubtract;break;
    case 0x8007:p.blend_operation=gpu::BlendOperation::Min;break;
    case 0x8008:p.blend_operation=gpu::BlendOperation::Max;break;
    case 0xF005:p.blend_operation=gpu::BlendOperation::ReverseSubtractSigned;break;
    case 0xF006:p.blend_operation=gpu::BlendOperation::AddSigned;break;
    default:break;
    }
    auto cw=k[4];p.color_write_mask=((cw>>16)&1)|((cw>>8)&1)<<1|(cw&1)<<2|((cw>>24)&1)<<3;
    p.depth_enabled=k[5]!=0;p.depth_write=k[6]!=0;p.depth_compare=DecodeCompare(k[7]);
    p.stencil_enabled=k[8]!=0;p.stencil_compare=DecodeCompare(k[9]);
    p.stencil_read_mask=k[10]&255;p.stencil_write_mask=k[11]&255;
    p.stencil_fail=DecodeStencil(k[12]);p.stencil_depth_fail=DecodeStencil(k[13]);p.stencil_pass=DecodeStencil(k[14]);
    p.cull=k[15]==0?gpu::CullMode::None:k[15]==0x900?gpu::CullMode::Clockwise:gpu::CullMode::CounterClockwise;
    p.fill=k[16]==0x1B01?gpu::FillMode::Wireframe:gpu::FillMode::Solid;
    p.depth_bias_enabled=k[17]!=0;p.depth_bias=std::bit_cast<float>(k[18]);p.slope_bias=std::bit_cast<float>(k[19]);p.depth_range=std::bit_cast<float>(k[20]);
    return p;
}
inline gpu::PipelineDynamicState DecodePipelineDynamic(const gpu::State& s) {
    gpu::PipelineDynamicState p;
    const auto color=s.controls.blend_color;
    p.blend_unorm8={uint8_t(color>>16),uint8_t(color>>8),uint8_t(color),uint8_t(color>>24)};
    p.blend_encoding=gpu::BlendConstantEncoding::Unorm8;
    p.stencil_reference=s.controls.stencil_reference&255;
    return p;
}
// Reads the exact consumer snapshot on every draw; no live producer pointer,
// setter-order assumption or retained State reference. Cache is backend-owned.
class NativePipelineSource final : public gpu::PipelineSource {
    temp_recomp::NativePipelineCache<PipelineKey,gpu::PipelineState> cache_;
    bool published_=false;
public:
    explicit NativePipelineSource(bool published=false):published_(published) {}
    gpu::PipelineDynamicState Dynamic(const gpu::State& s) override { return published_?s.pipeline_dynamic:DecodePipelineDynamic(s); }
    const gpu::PipelineState& Capture(const gpu::State& s) override {
        if(published_)return s.pipeline;
        return CaptureKey(ReadPipelineKey(s));
    }
    const gpu::PipelineState& CaptureKey(const PipelineKey& key) {
        RefreshKey(key);
        return cache_.Prepared();
    }
    bool RefreshKey(const PipelineKey& key) { return cache_.Refresh(key,DecodePipeline); }
    const gpu::PipelineState& Prepared() const noexcept { return cache_.Prepared(); }
};
} // namespace xdk
