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

#include "d3d12_readback_mapping.h"

#include <cstdint>
#include <memory>
#include <stdexcept>

namespace temp_recomp {

class D3D12DepthPack {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline_;

    static constexpr auto kDepthPlaneRead = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    static constexpr auto kStencilPlaneRead = DXGI_FORMAT_X24_TYPELESS_G8_UINT;

    static bool SupportsShaderLoad(ID3D12Device& device, DXGI_FORMAT format) {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
        return SUCCEEDED(device.CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) &&
            (support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD);
    }

    static D3D12ReadbackBuffer CreateBuffer(ID3D12Device& device, uint64_t bytes, D3D12_HEAP_TYPE heap_type,
                                           D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES initial) {
        D3D12_HEAP_PROPERTIES heap{heap_type};
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        description.Width = bytes;
        description.Height = 1;
        description.DepthOrArraySize = 1;
        description.MipLevels = 1;
        description.SampleDesc.Count = 1;
        description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        description.Flags = flags;
        D3D12ReadbackBuffer buffer;
        if (FAILED(device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                                                   initial, nullptr, IID_PPV_ARGS(&buffer))))
            throw std::runtime_error("Native depth readback buffer allocation failed");
        return buffer;
    }

public:
    enum class Encoding : uint32_t { D16, D24Stencil8, F16 };
    struct Layout {
        uint32_t logical_width, logical_height, native_width, native_height, extra_width;
        Encoding encoding;
    };
    static_assert(sizeof(Layout) == 6 * sizeof(uint32_t));

    enum class Readback { Packed, MappedFloat, ExactPlanes };
    struct Plan {
        Readback path;
        uint64_t bytes;
    };

    static Plan SelectReadback(ID3D12Device& device, const Layout& layout, uint64_t limit) {
        constexpr uint32_t max_extent = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        if (!layout.logical_width || !layout.logical_height || !layout.native_width || !layout.native_height ||
            layout.logical_width > max_extent || layout.logical_height > max_extent ||
            layout.native_width > max_extent || layout.native_height > max_extent || layout.extra_width > max_extent ||
            layout.encoding > Encoding::F16)
            throw std::invalid_argument("Unsupported native depth pack extent");
        const bool stencil = layout.encoding == Encoding::D24Stencil8;
        const bool floating = layout.encoding == Encoding::F16;
        const uint64_t row = (uint64_t(layout.logical_width) * (stencil ? 4 : 2) + 3) & ~uint64_t{3};
        const uint64_t bytes = row * layout.logical_height;
        if (bytes > limit) throw std::length_error("Native packed depth exceeds the readback limit");

        const bool depth_load = SupportsShaderLoad(device, floating ? DXGI_FORMAT_R32_FLOAT : kDepthPlaneRead);
        if (floating) {
            // Packing pays off at a large native footprint with at least
            // an eightfold reduction in the transferred bytes.
            constexpr uint64_t minimum = 1920u * 1440 * sizeof(float);
            const auto native_bytes = uint64_t(layout.native_width) * layout.native_height * sizeof(float);
            if (!depth_load || native_bytes < minimum || native_bytes / 8 < bytes)
                return {Readback::MappedFloat, bytes};
        }
        if ((stencil && layout.native_width == layout.logical_width &&
             layout.native_height == layout.logical_height && layout.extra_width == 0) ||
            !depth_load || (stencil && !SupportsShaderLoad(device, kStencilPlaneRead)))
            return {Readback::ExactPlanes, bytes};
        return {Readback::Packed, bytes};
    }

    static D3D12ReadbackBuffer CreateReadback(ID3D12Device& device, uint64_t bytes) {
        return CreateBuffer(device, bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE,
                            D3D12_RESOURCE_STATE_COPY_DEST);
    }

    static Microsoft::WRL::ComPtr<ID3D12Resource> CreatePacked(ID3D12Device& device, uint64_t bytes) {
        return CreateBuffer(device, bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }

    static std::shared_ptr<const uint8_t> MapCompleted(D3D12ReadbackBuffer buffer, D3D12_RANGE range) {
        auto mapping = std::make_shared<D3D12ReadbackMapping>();
        if (FAILED(mapping->MapCompletedRange(std::move(buffer), range, 0, nullptr)))
            throw std::runtime_error("Native depth readback map failed");
        const auto* pixels = mapping->bytes.data();
        return {std::move(mapping), pixels};
    }

    static void WriteViews(ID3D12Device& device, ID3D12Resource& target, Encoding encoding,
                           D3D12_CPU_DESCRIPTOR_HANDLE depth, D3D12_CPU_DESCRIPTOR_HANDLE stencil) {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        view.Format = encoding == Encoding::F16 ? DXGI_FORMAT_R32_FLOAT : kDepthPlaneRead;
        device.CreateShaderResourceView(&target, &view, depth);
        const bool has_stencil = encoding == Encoding::D24Stencil8;
        view.Texture2D.PlaneSlice = has_stencil ? 1 : 0;
        view.Format = has_stencil ? kStencilPlaneRead : DXGI_FORMAT_R8G8_UINT;
        device.CreateShaderResourceView(has_stencil ? &target : nullptr, &view, stencil);
    }

    void Initialize(ID3D12Device* device, D3D12_SHADER_BYTECODE compute_shader) {
        if (pipeline_) return;
        const D3D12_DESCRIPTOR_RANGE views{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        D3D12_ROOT_PARAMETER parameters[3]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable = {1, &views};
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[1].Descriptor = {0, 0};
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[2].Constants = {0, 0, 6};
        const D3D12_ROOT_SIGNATURE_DESC description{3, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        Microsoft::WRL::ComPtr<ID3DBlob> signature;
        Microsoft::WRL::ComPtr<ID3D12RootSignature> root;
        if (FAILED(D3D12SerializeRootSignature(&description, D3D_ROOT_SIGNATURE_VERSION_1, &signature, nullptr)) ||
            FAILED(device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                               IID_PPV_ARGS(&root))))
            throw std::runtime_error("Native linear depth packing root signature failed");
        D3D12_COMPUTE_PIPELINE_STATE_DESC state{};
        state.pRootSignature = root.Get();
        state.CS = compute_shader;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
        if (FAILED(device->CreateComputePipelineState(&state, IID_PPV_ARGS(&pipeline))))
            throw std::runtime_error("Native linear depth packing pipeline failed");
        root_ = std::move(root);
        pipeline_ = std::move(pipeline);
    }

    void Record(ID3D12GraphicsCommandList* list, const Layout& layout, D3D12_GPU_DESCRIPTOR_HANDLE views,
                D3D12_GPU_VIRTUAL_ADDRESS destination) const {
        list->SetComputeRootSignature(root_.Get());
        list->SetPipelineState(pipeline_.Get());
        list->SetComputeRootDescriptorTable(0, views);
        list->SetComputeRootUnorderedAccessView(1, destination);
        list->SetComputeRoot32BitConstants(2, sizeof(Layout) / sizeof(uint32_t), &layout, 0);
        const auto jobs_w = layout.encoding == Encoding::D24Stencil8 ? layout.logical_width :
            (layout.logical_width + 1) / 2;
        list->Dispatch((jobs_w + 7) / 8, (layout.logical_height + 7) / 8, 1);
    }
};

} // namespace temp_recomp
