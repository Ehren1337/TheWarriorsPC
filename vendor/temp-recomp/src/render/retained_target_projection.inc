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
// Carried forward from the project's bundled runtime/gpu/retained_target_projection.inc.
#include "retained_projection_vs.generated.h"
#include "retained_projection_color.generated.h"
#include "retained_projection_depth.generated.h"
#include "retained_projection_stencil.generated.h"

namespace {
uint32_t RetainedExtraWidth(float offset) {
    const float twice = offset * 2;
    if (!(twice >= 0 && twice <= D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) || std::trunc(twice) != twice)
        throw std::invalid_argument("Invalid retained render target viewport offset");
    return static_cast<uint32_t>(twice);
}
}

ID3D12PipelineState* D3D12Backend::RetainedProjectionPipeline(DXGI_FORMAT format, bool depth_target,
                                                              uint8_t stencil_bit) {
    constexpr auto base = UINT64_C(0x52455441494e0000);
    const auto key = base | (uint64_t(format) << 8) | stencil_bit | (uint64_t(!depth_target) << 16);
    auto& pipeline = blit_psos_[key];
    if (pipeline) return pipeline.Get();
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root_.Get();
    desc.VS = {kRetainedProjectionVS, sizeof(kRetainedProjectionVS)};
    if (depth_target && stencil_bit) desc.PS = {kRetainedStencilPS, sizeof(kRetainedStencilPS)};
    else if (depth_target) desc.PS = {kRetainedDepthPS, sizeof(kRetainedDepthPS)};
    else desc.PS = {kRetainedColorPS, sizeof(kRetainedColorPS)};
    desc.SampleMask = UINT_MAX;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    auto& depth = desc.DepthStencilState;
    depth.DepthEnable = depth_target && !stencil_bit;
    depth.DepthWriteMask = depth.DepthEnable ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    depth.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    depth.StencilEnable = stencil_bit != 0;
    depth.StencilReadMask = UINT8_MAX;
    depth.StencilWriteMask = stencil_bit;
    depth.FrontFace = depth.BackFace = {
        D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_REPLACE, D3D12_COMPARISON_FUNC_ALWAYS,
    };
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    if (depth_target) desc.DSVFormat = format;
    else {
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = format;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    }
    desc.SampleDesc.Count = 1;
    if (FAILED(dev_->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline))))
        throw std::runtime_error("Retained target projection pipeline creation failed");
    return pipeline.Get();
}

void D3D12Backend::ReprojectRetainedTarget(RetainedGpuTarget& source, Target& destination,
                                           const RetainedTargetBinding& binding, bool complete) {
    const uint32_t old_extra = RetainedExtraWidth(source.x_offset);
    const uint32_t new_extra = RetainedExtraWidth(destination.dx);
    if (!source.width || !source.height || !destination.w || !destination.h ||
        destination.gw > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        destination.gh > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        throw std::invalid_argument("Invalid retained render target projection dimensions");

    std::array<uint32_t,4> guest_layout{};
    ComPtr<ID3D12Resource> guest_upload;
    uint32_t guest_words = 1;
    if (binding.guest_depth) {
        const auto& bytes = *binding.guest_depth;
        const auto& layout = binding.surface.storage.layout;
        const auto format = (binding.surface.format >> 8) & 255u;
        const bool f16 = temp_recomp::IsFloat16Depth(format);
        const bool f24 = temp_recomp::IsF24Depth(format);
        const bool d16 = temp_recomp::IsDepth16(format);
        const auto extent = temp_recomp::CopyMemoryExtent(layout);
        if (!destination.depth || (!f16 && !f24 && !temp_recomp::IsFixedDepth(format)) ||
            layout.width != destination.gw || layout.height != destination.gh ||
            layout.block_width != 1 || layout.block_height != 1 || layout.unit_bytes != (d16 || f16 ? 2u : 4u) ||
            !extent || extent > bytes.size() || bytes.size() > temp_recomp::TargetSnapshot::DefaultLimit ||
            (layout.order == temp_recomp::CopyLayout::Linear &&
                (!layout.pitch || layout.pitch % layout.unit_bytes)))
            throw std::invalid_argument("Invalid guest depth restore bytes");
        guest_layout[0] = f24 ? 4u : f16 ? 3u : d16 ? 1u : 2u;
        if (layout.order == temp_recomp::CopyLayout::Linear)
            guest_layout[1] = layout.pitch;
        else
            temp_recomp::CopyMortonMasks(layout.width, layout.height, guest_layout[2], guest_layout[3]);

        guest_words = uint32_t((bytes.size() + 3) / 4);
        const size_t upload_bytes = size_t(guest_words) * 4;
        uint8_t* upload = nullptr;
        if (FAILED(temp_recomp::CreateD3D12UploadBuffer(dev_.Get(), upload_bytes, guest_upload, upload)))
            throw std::runtime_error("Guest depth restore upload allocation failed");
        std::memcpy(upload, bytes.data(), bytes.size());
        if (upload_bytes > bytes.size()) std::memset(upload + bytes.size(), 0, upload_bytes - bytes.size());
        D3D12_RANGE written{0, upload_bytes};
        guest_upload->Unmap(0, &written);
    }

    std::array<ID3D12PipelineState*, 9> pipelines{};
    const auto source_depth = destination.depth ? source.resource->GetDesc().Format : DXGI_FORMAT_UNKNOWN;
    const auto stencil_format = destination.depth ? StencilSample(source_depth) : DXGI_FORMAT_UNKNOWN;
    const bool stencil = stencil_format != DXGI_FORMAT_UNKNOWN;
    const auto passes = stencil ? static_cast<unsigned>(pipelines.size()) : 1u;
    if (destination.depth) {
        const auto dsv = DepthView(destination.depth_storage);
        pipelines[0] = RetainedProjectionPipeline(dsv, true, 0);
        for (unsigned pass = 1; pass < passes; ++pass)
            pipelines[pass] = RetainedProjectionPipeline(dsv, true, uint8_t(1u << (pass - 1)));
    } else {
        pipelines[0] = RetainedProjectionPipeline(destination.fmt, false, 0);
    }

    const auto sampler = EnsureBlitSamplers();
    const auto slot = AllocSrvSlots(3);
    auto constants = Upload(passes * 256, 256);
    for (unsigned pass = 0; pass < passes; ++pass) {
        const uint32_t data[16] = {
            destination.gw, destination.gh, pass ? 1u << (pass - 1) : 0u, 0,
            source.width, source.height, old_extra, 0,
            destination.w, destination.h, new_extra, 0,
            guest_layout[0], guest_layout[1], guest_layout[2], guest_layout[3],
        };
        std::memcpy(constants.cpu + 256 * pass, data, sizeof(data));
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = destination.depth ? DepthSample(source_depth) : source.format;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    dev_->CreateShaderResourceView(source.resource.Get(), &view, srv_addresses_.Cpu(slot));
    if (stencil) {
        view.Format = stencil_format;
        view.Texture2D.PlaneSlice = 1;
        dev_->CreateShaderResourceView(source.resource.Get(), &view, srv_addresses_.Cpu(slot + 1));
    } else {
        dev_->CreateShaderResourceView(nullptr, &view, srv_addresses_.Cpu(slot + 1));
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC guest_view{};
    guest_view.Format = DXGI_FORMAT_R32_UINT;
    guest_view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    guest_view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    guest_view.Buffer.NumElements = guest_words;
    dev_->CreateShaderResourceView(guest_upload.Get(), &guest_view, srv_addresses_.Cpu(slot + 2));

    // The source and replacement stay owned until submission completes.
    device_work_dirty_ = true;
    auto& owners = CurrentFrame().garbage;
    owners.reserve(owners.size() + 2 + bool(guest_upload));
    owners.push_back(source.resource);
    owners.push_back(destination.res);
    if (guest_upload) owners.push_back(std::move(guest_upload));
    Transition(source.resource.Get(), source.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (destination.depth) {
        const auto dsv = target_views_.Depth(destination.view);
        if (stencil) List()->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_STENCIL, 1, 0, 0, nullptr);
        List()->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
        SetFullViewport(destination.w, destination.h);
        draw_bindings_.Stencil(cl_.Get(), UINT8_MAX);
        for (unsigned pass = 0; pass < passes; ++pass)
            DrawFullScreen(pipelines[pass], constants.gpu + 256 * pass, slot, sampler);
    } else {
        Transition(destination.res.Get(), destination.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        SetBlitTarget(target_views_.Color(destination.view), destination.w, destination.h);
        DrawFullScreen(pipelines[0], constants.gpu, slot, sampler);
    }
    bound_rt_ = bound_ds_ = nullptr;
    if (complete) Flush();
}
