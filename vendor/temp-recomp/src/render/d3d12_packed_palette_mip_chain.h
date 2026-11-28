#pragma once

#include "gpu_image_decode.h"
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <utility>

namespace temp_recomp {

enum class PackedPaletteMipLayout { Square256, Square128 };

// The layout must match the precompiled shader. The last 1x1 mip of the
// 128-texel chain occupies one aligned source word.
inline bool CanDecodePackedPaletteMipChain(std::span<const GpuImageDecodePlan> plans,
    std::span<const D3D12_GPU_VIRTUAL_ADDRESS> levels, D3D12_GPU_VIRTUAL_ADDRESS palette,
    PackedPaletteMipLayout layout = PackedPaletteMipLayout::Square256) noexcept {
    const bool is_128 = layout == PackedPaletteMipLayout::Square128;
    const unsigned level_count = is_128 ? 8 : 6;
    const uint64_t chain_bytes = is_128 ? 21848 : 87360;
    const uint32_t base_side = is_128 ? 128 : 256;
    if (plans.size() != level_count || levels.size() != level_count ||
        !palette || palette % 4 || palette > UINT64_MAX - 1024) return false;
    auto expected = levels.front();
    if (!expected || expected % 4 || expected > UINT64_MAX - chain_bytes) return false;
    for (unsigned mip = 0; mip < level_count; ++mip) {
        const auto& plan = plans[mip];
        const uint32_t side = base_side >> mip;
        const uint32_t bytes = side * side;
        if (levels[mip] != expected || plan.constants[0] != side || plan.constants[1] != side ||
            plan.constants[2] != uint32_t(GpuImageEncoding::Palette8) ||
            plan.constants[4] != ((bytes - 1) & 0x55555555u) ||
            plan.constants[5] != ((bytes - 1) & 0xaaaaaaaau) ||
            plan.constants[6] != uint32_t(side > 1) || plan.constants[7] != 1 || plan.source_bytes != bytes) return false;
        expected += plan.AlignedSourceBytes();
    }
    return true;
}

class D3D12PackedPaletteMipChain {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline_;
    const PackedPaletteMipLayout layout_;

public:
    explicit D3D12PackedPaletteMipChain(PackedPaletteMipLayout layout = PackedPaletteMipLayout::Square256)
        : layout_(layout) {}

    bool Ready() const noexcept { return bool(pipeline_); }

    HRESULT Initialize(ID3D12Device& device, D3D12_SHADER_BYTECODE shader) {
        if (Ready() || !shader.pShaderBytecode || !shader.BytecodeLength) return E_INVALIDARG;
        using Microsoft::WRL::ComPtr;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
            layout_ == PackedPaletteMipLayout::Square128 ? 8u : 6u, 0, 0, 0};
        D3D12_ROOT_PARAMETER inputs[3]{};
        inputs[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        inputs[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        inputs[1].Descriptor.ShaderRegister = 1;
        inputs[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        inputs[2].DescriptorTable = {1, &range};
        const D3D12_ROOT_SIGNATURE_DESC signature{3, inputs, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> root_code;
        auto hr = D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, &root_code, nullptr);
        if (FAILED(hr)) return hr;
        ComPtr<ID3D12RootSignature> root;
        hr = device.CreateRootSignature(0, root_code->GetBufferPointer(), root_code->GetBufferSize(), IID_PPV_ARGS(&root));
        if (FAILED(hr)) return hr;
        const D3D12_COMPUTE_PIPELINE_STATE_DESC desc{root.Get(), shader};
        ComPtr<ID3D12PipelineState> pipeline;
        hr = device.CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline));
        if (FAILED(hr)) return hr;
        root_ = std::move(root);
        pipeline_ = std::move(pipeline);
        return S_OK;
    }

    // Caller keeps the mip UAVs and the source bytes alive through
    // execution of the recording and its fence.
    void Record(ID3D12GraphicsCommandList& list, D3D12_GPU_VIRTUAL_ADDRESS source,
                D3D12_GPU_VIRTUAL_ADDRESS palette, D3D12_GPU_DESCRIPTOR_HANDLE destination) const {
        list.SetComputeRootSignature(root_.Get());
        list.SetPipelineState(pipeline_.Get());
        list.SetComputeRootShaderResourceView(0, source);
        list.SetComputeRootShaderResourceView(1, palette);
        list.SetComputeRootDescriptorTable(2, destination);
        list.Dispatch(layout_ == PackedPaletteMipLayout::Square128 ? 86 : 342, 1, 1);
    }
};

} // namespace temp_recomp
