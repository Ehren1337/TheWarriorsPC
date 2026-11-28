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

#include <d3d12.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace temp_recomp {

struct D3D12FullscreenTables {
    D3D12_GPU_DESCRIPTOR_HANDLE images;
    D3D12_GPU_DESCRIPTOR_HANDLE samplers;
};

// Record into an ordered list with its graphics root signature set. The
// resolver may allocate samplers and bind a different descriptor heap, so
// both root tables must be resolved and written after that operation.
template<class DrawBindings, class ResolveTables>
void RecordD3D12FullscreenTriangle(ID3D12GraphicsCommandList& list, DrawBindings& bindings,
                                   ID3D12PipelineState* pipeline, D3D12_GPU_VIRTUAL_ADDRESS constants,
                                   ResolveTables&& resolve_tables) {
    bindings.Pipeline(&list, pipeline);
    list.SetGraphicsRootConstantBufferView(0, constants);
    list.SetGraphicsRootConstantBufferView(1, constants);
    // Older binding adapters issue every constant write without caching it.
    if constexpr (requires { bindings.InvalidateConstants(); }) bindings.InvalidateConstants();
    const auto tables = resolve_tables();
    bindings.Table(&list, 2, tables.images);
    bindings.Table(&list, 3, tables.samplers);
    bindings.Topology(&list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list.DrawInstanced(3, 1, 0, 0);
}

inline void WriteD3D12FullscreenTexture(ID3D12Device& device, ID3D12Resource* texture,
                                        DXGI_FORMAT format, D3D12_CPU_DESCRIPTOR_HANDLE destination) {
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = format;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    device.CreateShaderResourceView(texture, &view, destination);
}

inline void WriteD3D12FullscreenSamplers(ID3D12Device& device, D3D12_CPU_DESCRIPTOR_HANDLE first,
                                         uint32_t increment) {
    D3D12_SAMPLER_DESC sampler{};
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    for (unsigned index = 0; index < 4; ++index) {
        sampler.Filter = index == 0 ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
        device.CreateSampler(&sampler, {first.ptr + size_t(index) * increment});
    }
}

inline std::array<float, 8> D3D12BlitConstants(const float uv[4], bool gamma, bool preserve_alpha,
                                               uint32_t taps, float multiplier) noexcept {
    return {uv[0], uv[1], uv[2], uv[3], gamma ? 1.0f : 0.0f, preserve_alpha ? 1.0f : 0.0f,
            float(taps), multiplier};
}

// The full opaque SDR blit has no crop, gamma LUT, or per-draw constants.
inline bool CanDrawLinearPresent(const D3D12_RESOURCE_DESC& source, float range) noexcept {
    return range == 1.0f && source.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
           source.Format == DXGI_FORMAT_B8G8R8A8_UNORM && source.Width && source.Height &&
           source.DepthOrArraySize == 1 && source.MipLevels == 1 && source.SampleDesc.Count == 1 &&
           !source.SampleDesc.Quality && !(source.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
}

template<class DrawBindings>
void RecordD3D12LinearPresent(ID3D12GraphicsCommandList& list, DrawBindings& bindings,
                             ID3D12PipelineState& pipeline, D3D12FullscreenTables tables) {
    bindings.Pipeline(&list, &pipeline);
    bindings.Table(&list, 2, tables.images);
    bindings.Table(&list, 3, tables.samplers);
    bindings.Topology(&list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list.DrawInstanced(3, 1, 0, 0);
}

} // namespace temp_recomp
