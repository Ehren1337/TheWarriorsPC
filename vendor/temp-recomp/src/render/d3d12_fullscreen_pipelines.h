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
// Fullscreen pipeline and shader ownership from the project's bundled D3D12 renderer.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <climits>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>

namespace temp_recomp {

enum class D3D12FullscreenPass : uint32_t {
    Blit,
    BlitPremultiplied,
    DepthCopy,
    DepthF24ToUnorm,
    DepthUnormToF24,
    Hdr,
    BlitUnscaled,
    BlitLinear,
    DepthBytes,
    DepthF24Bytes,
    SignedFromBytes,
    BytesFromSigned,
};

struct D3D12FullscreenBytecode {
    D3D12_SHADER_BYTECODE vertex{}, pixel{};
};

namespace fullscreen_detail {
inline constexpr char kBlitHlsl[] = R"(
cbuffer B : register(b1) { float4 uvrect; float4 opts; };
Texture2D img : register(t0);
Texture2D lut : register(t1);
SamplerState ls : register(s0);
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    float2 t = float2((id << 1) & 2, id & 2);
    o.p = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uvrect.xy + t * uvrect.zw;
    return o;
}
float4 psmain(O i) : SV_Target {
    float4 c = 0;
    int n = max((int)opts.z, 1);
    float2 px = fwidth(i.uv);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) c += img.SampleLevel(ls, i.uv + px * ((float2(x, y) + 0.5) / n - 0.5), 0);
    c /= n * n;
    c.rgb *= opts.w;
    if (opts.x > 0) c.rgb = float3(lut.Sample(ps, float2(c.r, 0.5)).r, lut.Sample(ps, float2(c.g, 0.5)).g, lut.Sample(ps, float2(c.b, 0.5)).b);
    return float4(c.rgb, opts.y > 0 ? c.a : 1);
}
)";

inline constexpr char kDepthHlsl[] = R"(
Texture2D<float> img : register(t0);
SamplerState ps : register(s1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float psmain(O i) : SV_Depth { return img.SampleLevel(ps, i.uv, 0); }
)";

// The four stored bytes of a 24-bit depth buffer, lowest address in red:
// stencil, then the depth code from its low byte up.
inline constexpr char kDepthBytesHlsl[] = R"(
Texture2D<float> depth : register(t0);
Texture2D<uint2> stencil : register(t1);
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 bytes(int2 at, float unit) {
    const uint code = min(uint(unit * 16777216), 0xffffff);
    return float4(stencil.Load(int3(at, 0)).g, code & 255, code >> 8 & 255, code >> 16) / 255;
}
// The two 24-bit depth normalizations differ by one float step for positive codes.
float4 psmain(float4 p : SV_Position) : SV_Target {
    const uint word = asuint(depth.Load(int3(p.xy, 0)));
    return bytes(int2(p.xy), word ? asfloat(word - 1) : 0);
}
float4 psf24(float4 p : SV_Position) : SV_Target {
    return bytes(int2(p.xy), depth.Load(int3(p.xy, 0)));
}
)";

// For a full-size, untransformed output. Write opaque alpha just like the
// ordinary presentation shader, even if the source stores another value.
inline constexpr char kUnscaledHlsl[] = R"(
Texture2D<float4> img : register(t0);
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 psmain(float4 position : SV_Position) : SV_Target {
    return float4(img.Load(int3(int2(position.xy), 0)).rgb, 1);
}
)";

// The full opaque blit with one linear sample and no color adjustment.
inline constexpr char kLinearPresentHlsl[] = R"(
Texture2D<float4> img : register(t0);
SamplerState linear_clamp : register(s0);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float4 psmain(O i) : SV_Target {
    return float4(img.SampleLevel(linear_clamp, i.uv, 0).rgb, 1);
}
)";

inline constexpr char kHdrHlsl[] = R"(
cbuffer B : register(b1) { float4 tone; float4 roll; };
Texture2D img : register(t0);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
static const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
float Pq(float nits) {
    float y = pow(nits / 10000, m1);
    return pow((c1 + c2 * y) / (1 + c3 * y), m2);
}
float Nits(float e) {
    float x = pow(e, 1 / m2);
    return 10000 * pow(max(x - c1, 0) / (c2 - c3 * x), 1 / m1);
}
float4 psmain(O i) : SV_Target {
    float3 c = img.Load(int3(i.p.xy, 0)).rgb;
    float3 l = tone.y > 0 ? pow(c, 2.2) : (c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4));
    l *= tone.x;
    if (tone.z < 1) {
        float m = max(l.r, max(l.g, l.b));
        float e = Pq(m * 80) / tone.w;
        if (e > tone.z) {
            float t = (e - tone.z) / (1 - tone.z), t2 = t * t, t3 = t2 * t;
            e = (2 * t3 - 3 * t2 + 1) * tone.z + (t3 - 2 * t2 + t) * (1 - tone.z) + (3 * t2 - 2 * t3) * roll.x;
            l *= Nits(e * tone.w) / (m * 80);
        }
    }
    return float4(l, 1);
}
)";

// The console's signed blend equations read and write a colour target's bytes as two's complement: 0x7F is 1,
// 0x81 and 0x80 are -1. Signed normalized storage holds the same bytes, so both directions are exact.
inline constexpr char kSignedBytesHlsl[] = R"(
Texture2D<float4> img : register(t0);
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 psunpack(float4 p : SV_Position) : SV_Target {
    return round(img.Load(int3(p.xy, 0)) * 255) / 255;
}
float4 pspack(float4 p : SV_Position) : SV_Target {
    return round(saturate(img.Load(int3(p.xy, 0))) * 255) / 255;
}
)";

} // namespace fullscreen_detail

// Calls are serialized by the renderer. Keep this owner alive through GPU drain.
class D3D12FullscreenPipelines {
    using Pass = D3D12FullscreenPass;
    using Pipeline = Microsoft::WRL::ComPtr<ID3D12PipelineState>;
    std::unordered_map<uint64_t, Pipeline> pipelines_;

    static uint64_t Key(Pass pass, DXGI_FORMAT format) noexcept {
        return (uint64_t(pass) << 32) | uint32_t(format);
    }

public:
    D3D12FullscreenPipelines() = default;
    D3D12FullscreenPipelines(const D3D12FullscreenPipelines&) = delete;
    D3D12FullscreenPipelines& operator=(const D3D12FullscreenPipelines&) = delete;

    size_t size() const noexcept { return pipelines_.size(); }

    ID3D12PipelineState* Find(Pass pass, DXGI_FORMAT format) const {
        const auto it = pipelines_.find(Key(pass, format));
        return it != pipelines_.end() ? it->second.Get() : nullptr;
    }

    template<class Compile>
    ID3D12PipelineState* Get(Pass pass, DXGI_FORMAT format, ID3D12Device& device,
                             ID3D12RootSignature& root, Compile&& compile,
                             D3D12FullscreenBytecode bytecode = {}) {
        auto& pipeline = pipelines_[Key(pass, format)];
        if (pipeline) return pipeline.Get();

        const bool src_f24 = pass == Pass::DepthF24ToUnorm;
        const bool mixed = src_f24 || pass == Pass::DepthUnormToF24;
        const bool depth = mixed || pass == Pass::DepthCopy;
        const bool depth_bytes = pass == Pass::DepthBytes || pass == Pass::DepthF24Bytes;
        const bool signed_bytes = pass == Pass::SignedFromBytes || pass == Pass::BytesFromSigned;
        if (!bytecode.vertex.pShaderBytecode || !bytecode.pixel.pShaderBytecode) {
            std::string source = depth ? fullscreen_detail::kDepthHlsl :
                depth_bytes ? fullscreen_detail::kDepthBytesHlsl :
                signed_bytes ? fullscreen_detail::kSignedBytesHlsl :
                pass == Pass::Hdr ? fullscreen_detail::kHdrHlsl :
                pass == Pass::BlitUnscaled ? fullscreen_detail::kUnscaledHlsl :
                pass == Pass::BlitLinear ? fullscreen_detail::kLinearPresentHlsl : fullscreen_detail::kBlitHlsl;
            bytecode.vertex = compile(source, "vs", "vs_5_0");
            if (mixed) {
                // A color alias reinterprets the guest's bits. The two 24-bit
                // depth normalizations differ by one float step for positive codes.
                source += R"(
float psmixed(O i) : SV_Depth {
    const uint word = asuint(img.SampleLevel(ps, i.uv, 0));
    if (word == 0) return 0;
)";
                source += src_f24 ? "    return asfloat(word + 1);\n}\n" : "    return asfloat(word - 1);\n}\n";
            }
            bytecode.pixel = compile(source, mixed ? "psmixed" : pass == Pass::DepthF24Bytes ? "psf24" :
                                     pass == Pass::SignedFromBytes ? "psunpack" : pass == Pass::BytesFromSigned ? "pspack" : "psmain",
                                     "ps_5_0");
        }
        if (!bytecode.vertex.pShaderBytecode || !bytecode.pixel.pShaderBytecode) return nullptr;

        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = &root;
        desc.VS = bytecode.vertex;
        desc.PS = bytecode.pixel;
        desc.SampleMask = UINT_MAX;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.SampleDesc.Count = 1;
        if (depth) {
            desc.DepthStencilState.DepthEnable = TRUE;
            desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            desc.DSVFormat = format;
        } else {
            desc.NumRenderTargets = 1;
            desc.RTVFormats[0] = format;
            auto& blend = desc.BlendState.RenderTarget[0];
            blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            if (pass == Pass::BlitPremultiplied) {
                // Premultiplied color. Keep the destination alpha.
                blend.BlendEnable = TRUE;
                blend.SrcBlend = D3D12_BLEND_ONE;
                blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
                blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
                blend.DestBlendAlpha = D3D12_BLEND_ONE;
                blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            }
        }
        Pipeline created;
        if (FAILED(device.CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&created)))) return nullptr;
        pipeline = std::move(created);
        return pipeline.Get();
    }
};

} // namespace temp_recomp
