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
// Key and D3D12 descriptor construction from the project's bundled renderer.
#pragma once

#include "native_pipeline_state.h"

#include <bit>
#include <d3d12.h>
#include <climits>
#include <iterator>

namespace temp_recomp {

struct D3D12DrawPipelineKey {
    uint64_t vs;
    uint64_t ps;
    uint32_t regs;
    uint32_t topo;
    uint32_t has_rt;
    DXGI_FORMAT dsv_format;
    uint32_t elements[16];  // per register: DXGI format, buffer << 8, offset << 16
    uint32_t blend;
    uint32_t src;
    uint32_t dst;
    uint32_t op;
    uint32_t wmask;
    uint32_t zen;
    uint32_t zwrite;
    uint32_t zfunc;
    uint32_t sten;
    uint32_t sfunc;
    uint32_t smask;
    uint32_t swmask;
    uint32_t sfail;
    uint32_t szfail;
    uint32_t spass;
    uint32_t cull;
    uint32_t ccw;
    uint32_t fill;
    int32_t zbias;
    float zslope;
    uint32_t rtfmt;
    uint32_t scaled_line;
};

inline D3D12_BLEND NativeBlend(uint32_t factors, bool alpha) {
    static constexpr D3D12_BLEND values[] = {D3D12_BLEND_ZERO,D3D12_BLEND_ONE,D3D12_BLEND_SRC_COLOR,
        D3D12_BLEND_INV_SRC_COLOR,D3D12_BLEND_SRC_ALPHA,D3D12_BLEND_INV_SRC_ALPHA,D3D12_BLEND_DEST_ALPHA,
        D3D12_BLEND_INV_DEST_ALPHA,D3D12_BLEND_DEST_COLOR,D3D12_BLEND_INV_DEST_COLOR,D3D12_BLEND_SRC_ALPHA_SAT,
        D3D12_BLEND_BLEND_FACTOR,D3D12_BLEND_INV_BLEND_FACTOR};
    uint32_t v = (factors >> (alpha ? 8 : 0)) & 255;
    return v < std::size(values) ? values[v] : D3D12_BLEND_ONE;
}
struct D3D12DrawDynamicFields {
    bool blend_factor;
    bool stencil_reference;
};

inline D3D12DrawDynamicFields RequiredD3D12DrawDynamic(const D3D12DrawPipelineKey& key) {
    const auto uses_constant = [](uint32_t packed) {
        constexpr uint32_t first = uint32_t(gpu::BlendFactor::Constant);
        constexpr uint32_t last = uint32_t(gpu::BlendFactor::InvConstant);
        const auto reads_factor = [](uint32_t factor) { return factor - first <= last - first; };
        return reads_factor(packed & 255) || reads_factor((packed >> 8) & 255);
    };
    return {key.has_rt && key.blend && (uses_constant(key.src) || uses_constant(key.dst)), key.sten != 0};
}

// Publish only dynamic fields consumed by the selected pipeline. The binding
// cache still tracks the last value actually recorded on this command list.
template<class Bindings, class CommandList>
inline void RecordD3D12DrawDynamic(Bindings& bindings, CommandList* list,
    const gpu::PipelineDynamicState& state, D3D12DrawDynamicFields fields) {
    if (fields.blend_factor) {
        if (state.blend_encoding == gpu::BlendConstantEncoding::Unorm8) {
            float color[4];
            for (size_t i = 0; i < 4; ++i) color[i] = state.blend_unorm8[i] / 255.0f;
            bindings.Blend(list, color);
        } else {
            bindings.Blend(list, state.blend_constant.data());
        }
    }
    if (fields.stencil_reference) bindings.Stencil(list, state.stencil_reference & 255);
}

// The signed operations run on a float copy of the target (D3D12Backend::EnterSignedBlend), with the fragment's
// bytes read as two's complement by the pixel shader and both factors ONE: the console ignores them.
inline bool SignedBlendOp(uint32_t v) {
    return v == uint32_t(gpu::BlendOperation::AddSigned) || v == uint32_t(gpu::BlendOperation::ReverseSubtractSigned);
}
inline D3D12_BLEND_OP NativeBlendOp(uint32_t v) {
    if (v == uint32_t(gpu::BlendOperation::AddSigned)) return D3D12_BLEND_OP_ADD;
    if (v == uint32_t(gpu::BlendOperation::ReverseSubtractSigned)) return D3D12_BLEND_OP_REV_SUBTRACT;
    return v <= uint32_t(gpu::BlendOperation::Max) ? D3D12_BLEND_OP(v+1) : D3D12_BLEND_OP_ADD;
}
inline D3D12_COMPARISON_FUNC NativeCompare(uint32_t v) {
    return D3D12_COMPARISON_FUNC(v <= uint32_t(gpu::CompareFunction::Always) ? v+1 : 8);
}
inline D3D12_STENCIL_OP NativeStencil(uint32_t v) {
    return D3D12_STENCIL_OP(v <= uint32_t(gpu::StencilOperation::DecrementWrap) ? v+1 : 1);
}

// the key's vertex attributes, ATTR0 to ATTR15 in register order; returns how many
inline uint32_t FillInputLayout(const D3D12DrawPipelineKey& k, D3D12_INPUT_ELEMENT_DESC el[16]) {
    uint32_t n = 0;
    for (uint32_t registers = k.regs & 0xffff; registers; registers &= registers - 1) {
        const uint32_t r = std::countr_zero(registers);
        const uint32_t e = k.elements[r];
        el[n++] = {"ATTR", r, DXGI_FORMAT(e & 0xFF), (e >> 8) & 0xFF, e >> 16,
                   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
    }
    return n;
}

inline D3D12_PRIMITIVE_TOPOLOGY_TYPE TopologyType(uint32_t topo) {
    switch (topo) {
        case 0: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
        case 1: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
        default: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    }
}

inline void FillDepthStencilDesc(const D3D12DrawPipelineKey& k, D3D12_DEPTH_STENCIL_DESC& ds) {
    ds.DepthEnable = k.zen;
    ds.DepthWriteMask = k.zwrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = NativeCompare(k.zfunc);
    ds.StencilEnable = k.sten;
    ds.StencilReadMask = UINT8(k.smask);
    ds.StencilWriteMask = UINT8(k.swmask);
    D3D12_DEPTH_STENCILOP_DESC so{NativeStencil(k.sfail), NativeStencil(k.szfail), NativeStencil(k.spass), NativeCompare(k.sfunc)};
    ds.FrontFace = ds.BackFace = so;
}

// The caller owns the root signature, shaders and input layout until creation.
inline void FillD3D12DrawPipeline(const D3D12DrawPipelineKey& k, ID3D12RootSignature* root,
                                  D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps,
                                  D3D12_GRAPHICS_PIPELINE_STATE_DESC& d) {
    d.pRootSignature = root;
    d.VS = vs;
    d.PS = ps;
    auto& b = d.BlendState.RenderTarget[0];
    b.BlendEnable = k.blend;
    b.SrcBlend = NativeBlend(k.src, false);
    b.DestBlend = NativeBlend(k.dst, false);
    b.BlendOp = NativeBlendOp(k.op);
    b.SrcBlendAlpha = NativeBlend(k.src, true);
    b.DestBlendAlpha = NativeBlend(k.dst, true);
    b.BlendOpAlpha = NativeBlendOp(k.op);
    if (SignedBlendOp(k.op)) b.SrcBlend = b.DestBlend = b.SrcBlendAlpha = b.DestBlendAlpha = D3D12_BLEND_ONE;
    b.RenderTargetWriteMask = UINT8(k.wmask);
    d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = k.fill == uint32_t(gpu::FillMode::Wireframe) ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = k.cull ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
    d.RasterizerState.FrontCounterClockwise = k.ccw;
    d.RasterizerState.DepthBias = k.zbias;
    d.RasterizerState.SlopeScaledDepthBias = k.zslope;
    d.RasterizerState.DepthClipEnable = TRUE;
    FillDepthStencilDesc(k, d.DepthStencilState);
    d.PrimitiveTopologyType = TopologyType(k.topo);
    d.NumRenderTargets = k.has_rt ? 1 : 0;
    d.RTVFormats[0] = k.has_rt ? DXGI_FORMAT(k.rtfmt) : DXGI_FORMAT_UNKNOWN;
    d.DSVFormat = k.dsv_format;
    d.SampleDesc.Count = 1;
}

} // namespace temp_recomp
