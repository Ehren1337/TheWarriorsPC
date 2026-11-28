#pragma once

#include "d3d12_bgra_upload.h"
#include "d3d12_draw_bindings.h"

namespace temp_recomp {

inline bool SupportsUnscaledBgraPresent(ID3D12Device& device) noexcept {
    D3D12_FEATURE_DATA_FORMAT_SUPPORT format{DXGI_FORMAT_B8G8R8A8_UNORM};
    return SUCCEEDED(device.CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &format, sizeof(format))) &&
           (format.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD);
}

inline bool IsFullPresentationViewport(const D3D12_VIEWPORT& viewport, UINT width, UINT height) noexcept {
    return viewport.TopLeftX == 0 && viewport.TopLeftY == 0 &&
           viewport.Width == float(width) && viewport.Height == float(height);
}

inline bool CanDrawUnscaledPresent(const D3D12_RESOURCE_DESC& source, const D3D12_VIEWPORT& viewport,
                                   UINT width, UINT height, float range) noexcept {
    constexpr float uv[4]{0, 0, 1, 1};
    return !(source.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) &&
           IsFullPresentationViewport(viewport, width, height) &&
           CanCopyFullBgraSurface(source, width, height, uv, range, false);
}

// The caller supplies the ordinary graphics root signature and transitioned
// resources. The unscaled shaders use only t0 and always write opaque alpha.
inline void RecordUnscaledPresent(ID3D12GraphicsCommandList& list, D3D12DrawBindings& bindings,
                                   ID3D12PipelineState& pipeline, D3D12_GPU_DESCRIPTOR_HANDLE image,
                                   D3D12_CPU_DESCRIPTOR_HANDLE output, const D3D12_VIEWPORT& viewport,
                                   UINT width, UINT height) {
    const D3D12_RECT scissor{0, 0, LONG(width), LONG(height)};
    list.OMSetRenderTargets(1, &output, FALSE, nullptr);
    bindings.Viewports(&list, 1, &viewport);
    bindings.Scissors(&list, 1, &scissor);
    bindings.Pipeline(&list, &pipeline);
    bindings.Table(&list, 2, image);
    bindings.Topology(&list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list.DrawInstanced(3, 1, 0, 0);
}

} // namespace temp_recomp
