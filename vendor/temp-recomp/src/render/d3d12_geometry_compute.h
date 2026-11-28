#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>

namespace temp_recomp {

// Record a precompiled ByteAddressBuffer -> RWByteAddressBuffer kernel on the
// renderer's direct list. The caller keeps the kernel and both disjoint resource
// slices alive through the list's completion and invalidates cached graphics PSO
// state after recording. Input must already be shader-readable, and the validated
// kernel must constrain its accesses to the two supplied slices (root descriptors
// have no size). Output becomes available to subsequent commands on the same queue.
class D3D12GeometryCompute {
public:
    using Constants = std::array<uint32_t, 8>;
    struct Slice {
        ID3D12Resource* resource = nullptr;
        uint64_t offset = 0;
        uint64_t bytes = 0;
    };

    HRESULT Initialize(ID3D12Device* device, D3D12_SHADER_BYTECODE shader) {
        if (!device || !shader.pShaderBytecode || !shader.BytecodeLength || pipeline_) {
            return E_INVALIDARG;
        }

        D3D12_ROOT_PARAMETER parameters[3]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[2].Constants.Num32BitValues = static_cast<UINT>(Constants{}.size());
        const D3D12_ROOT_SIGNATURE_DESC description{3, parameters, 0, nullptr,
                                                    D3D12_ROOT_SIGNATURE_FLAG_NONE};

        Microsoft::WRL::ComPtr<ID3DBlob> serialized;
        auto status = D3D12SerializeRootSignature(&description, D3D_ROOT_SIGNATURE_VERSION_1,
                                                   &serialized, nullptr);
        if (FAILED(status)) return status;

        Microsoft::WRL::ComPtr<ID3D12RootSignature> root;
        status = device->CreateRootSignature(0, serialized->GetBufferPointer(),
                                              serialized->GetBufferSize(), IID_PPV_ARGS(&root));
        if (FAILED(status)) return status;

        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_description{};
        pipeline_description.pRootSignature = root.Get();
        pipeline_description.CS = shader;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
        status = device->CreateComputePipelineState(&pipeline_description, IID_PPV_ARGS(&pipeline));
        if (FAILED(status)) return status;

        root_ = root;
        pipeline_ = pipeline;
        device_ = device;
        return S_OK;
    }

    bool ReadyFor(ID3D12Device* device) const noexcept { return pipeline_ && device == device_; }

    bool SupportsTarget(const Slice& target) const {
        return pipeline_ && ValidSlice(target, true);
    }

    bool Record(ID3D12GraphicsCommandList* list, const Slice& source, const Slice& target,
                D3D12_RESOURCE_STATES& target_state, const Constants& constants,
                UINT groups) const {
        if (!pipeline_ || !list || list->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT ||
            !groups || groups > D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION ||
            source.resource == target.resource || !ValidSlice(source, false) ||
            !ValidSlice(target, true) ||
            (target_state != D3D12_RESOURCE_STATE_COMMON &&
             target_state != D3D12_RESOURCE_STATE_GENERIC_READ)) {
            return false;
        }

        Microsoft::WRL::ComPtr<ID3D12Device> list_device;
        if (FAILED(list->GetDevice(IID_PPV_ARGS(&list_device))) || list_device.Get() != device_) {
            return false;
        }

        Transition(list, target.resource, target_state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->SetComputeRootSignature(root_.Get());
        list->SetPipelineState(pipeline_.Get());
        list->SetComputeRootShaderResourceView(0, source.resource->GetGPUVirtualAddress() + source.offset);
        list->SetComputeRootUnorderedAccessView(1, target.resource->GetGPUVirtualAddress() + target.offset);
        list->SetComputeRoot32BitConstants(2, static_cast<UINT>(constants.size()), constants.data(), 0);
        list->Dispatch(groups, 1, 1);
        Transition(list, target.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                   D3D12_RESOURCE_STATE_GENERIC_READ);
        target_state = D3D12_RESOURCE_STATE_GENERIC_READ;
        return true;
    }

private:
    bool ValidSlice(const Slice& slice, bool writable) const {
        if (!slice.resource || !slice.bytes || slice.bytes > UINT32_MAX ||
            slice.bytes % 4 || slice.offset % D3D12_RAW_UAV_SRV_BYTE_ALIGNMENT) {
            return false;
        }
        const auto description = slice.resource->GetDesc();
        if (description.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
            slice.offset > description.Width || slice.bytes > description.Width - slice.offset ||
            (writable && !(description.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) ||
            (!writable && (description.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))) {
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D12Device> resource_device;
        return SUCCEEDED(slice.resource->GetDevice(IID_PPV_ARGS(&resource_device))) &&
               resource_device.Get() == device_;
    }

    static void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                           D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1, &barrier);
    }

    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline_;
    ID3D12Device* device_ = nullptr;
};

} // namespace temp_recomp
