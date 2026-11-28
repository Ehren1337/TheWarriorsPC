#pragma once
#include "decode_and_expand_palette.h"
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdlib>

namespace temp_recomp {
enum class D3D12ImageDecodeTarget { Texture2D, ArraySlice };
enum class D3D12ImageDecodeStorage { Rgba, R, Rg };

constexpr DXGI_FORMAT D3D12DecodeTextureFormat(D3D12ImageDecodeStorage storage) noexcept {
    switch (storage) {
        case D3D12ImageDecodeStorage::R: return DXGI_FORMAT_R8_TYPELESS;
        case D3D12ImageDecodeStorage::Rg: return DXGI_FORMAT_R8G8_TYPELESS;
        case D3D12ImageDecodeStorage::Rgba: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    }
    return DXGI_FORMAT_UNKNOWN;
}

constexpr DXGI_FORMAT D3D12DecodeIntegerFormat(D3D12ImageDecodeStorage storage) noexcept {
    switch (storage) {
        case D3D12ImageDecodeStorage::R: return DXGI_FORMAT_R8_UINT;
        case D3D12ImageDecodeStorage::Rg: return DXGI_FORMAT_R8G8_UINT;
        case D3D12ImageDecodeStorage::Rgba: return DXGI_FORMAT_R8G8B8A8_UINT;
    }
    return DXGI_FORMAT_UNKNOWN;
}

inline bool SupportsPaletteUintStore(ID3D12Device* device, DXGI_FORMAT format) {
    if (!device || (format != DXGI_FORMAT_R8_UINT && format != DXGI_FORMAT_R8G8_UINT)) return false;
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
    return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) &&
           (support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) &&
           (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE);
}

// Native compute recording only. Caller owns heaps, immutable uploads, textures,
// resource barriers and completion. No hidden submission, wait or readback.
class D3D12ImageDecoder {
    Microsoft::WRL::ComPtr<ID3D12RootSignature>root_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>pipeline_;
    D3D12ImageDecodeTarget target_;
    bool expands_palette_ = false;
    ID3D12Device*device_=nullptr; // Root/PSO references retain the device.
public:
    explicit D3D12ImageDecoder(D3D12ImageDecodeTarget target = D3D12ImageDecodeTarget::Texture2D) noexcept
        : target_(target) {}

    std::optional<D3D12_UNORDERED_ACCESS_VIEW_DESC> DestinationView(
        const D3D12_RESOURCE_DESC& texture, uint32_t mip, uint32_t slice = 0) const noexcept {
        if (texture.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            (texture.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS &&
             texture.Format != DXGI_FORMAT_R8G8B8A8_UINT) ||
            !(texture.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ||
            texture.SampleDesc.Count != 1 || mip >= texture.MipLevels ||
            slice >= texture.DepthOrArraySize) return {};

        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R8G8B8A8_UINT;
        if (target_ == D3D12ImageDecodeTarget::ArraySlice) {
            if (texture.DepthOrArraySize < 2) return {};
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray = {mip, slice, 1, 0};
        } else {
            if (texture.DepthOrArraySize != 1) return {};
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipSlice = mip;
        }
        return view;
    }

    std::optional<D3D12_UNORDERED_ACCESS_VIEW_DESC> CompactPaletteView(
        const D3D12_RESOURCE_DESC& texture, uint32_t mip) const noexcept {
        if (target_ != D3D12ImageDecodeTarget::Texture2D ||
            texture.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            texture.DepthOrArraySize != 1 || texture.SampleDesc.Count != 1 ||
            !(texture.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ||
            mip >= texture.MipLevels) return {};
        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
        switch (texture.Format) {
        case DXGI_FORMAT_R8_TYPELESS: case DXGI_FORMAT_R8_UINT: view.Format = DXGI_FORMAT_R8_UINT; break;
        case DXGI_FORMAT_R8G8_TYPELESS: case DXGI_FORMAT_R8G8_UINT: view.Format = DXGI_FORMAT_R8G8_UINT; break;
        default: return {};
        }
        view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipSlice = mip;
        return view;
    }

    bool Ready()const noexcept{return bool(pipeline_);}
    bool ExpandsPalette() const noexcept { return expands_palette_; }
    HRESULT Initialize(ID3D12Device*device,ID3DBlob*prepared_code=nullptr,bool expand=false,
                       D3D12_SHADER_BYTECODE prepared={}){
        if (expand && target_ != D3D12ImageDecodeTarget::Texture2D) return E_INVALIDARG;
        if (bool(prepared.pShaderBytecode) != bool(prepared.BytecodeLength) ||
            (prepared.pShaderBytecode && prepared_code)) return E_INVALIDARG;
        if(!device)return E_INVALIDARG;
        if(Ready())return device_==device && expands_palette_==expand ? S_OK : E_INVALIDARG;
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{DXGI_FORMAT_R8G8B8A8_UINT};
        HRESULT status=device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof(support));
        if(FAILED(status))return status;
        if(!(support.Support1&D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW)||!(support.Support2&D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE))return E_NOTIMPL;
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,0};D3D12_ROOT_PARAMETER p[5]{};
        D3D12_DESCRIPTOR_RANGE compact{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,2,0,0};
        p[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;p[0].Descriptor={0,0};
        p[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;p[1].Constants={0,0,8};
        p[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;p[2].DescriptorTable={1,&range};
        p[3].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;p[3].Descriptor={1,0};
        p[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[4].DescriptorTable={1,&compact};
        D3D12_ROOT_SIGNATURE_DESC desc{expand ? 5u : 4u,p,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
        Microsoft::WRL::ComPtr<ID3DBlob>signature,code,error;
        status=D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&signature,&error);if(FAILED(status))return status;
        Microsoft::WRL::ComPtr<ID3D12RootSignature>root;
        status=device->CreateRootSignature(0,signature->GetBufferPointer(),signature->GetBufferSize(),IID_PPV_ARGS(&root));if(FAILED(status))return status;
        if (!prepared.pShaderBytecode) {
            const auto policy=std::getenv("TEMP_RECOMP_GPU_MORTON");
            auto source = GpuImageDecodeShader(policy);
            if (target_ == D3D12ImageDecodeTarget::ArraySlice) source = GpuImageDecodeArraySliceShader(policy);
            if (expand) source = DecodeAndExpandPaletteShader(policy);
            if(prepared_code)code=prepared_code;
            else{status=D3DCompile(source.data(),source.size(),"native_image_decode",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error);if(FAILED(status))return status;}
            if(!code||!code->GetBufferSize())return E_INVALIDARG;
            prepared={code->GetBufferPointer(),code->GetBufferSize()};
        }
        D3D12_COMPUTE_PIPELINE_STATE_DESC ps{};ps.pRootSignature=root.Get();ps.CS=prepared;
        Microsoft::WRL::ComPtr<ID3D12PipelineState>pipeline;
        status=device->CreateComputePipelineState(&ps,IID_PPV_ARGS(&pipeline));if(FAILED(status))return status;
        root_=std::move(root);pipeline_=std::move(pipeline);device_=device;expands_palette_=expand;return S_OK;
    }
    static D3D12_SHADER_RESOURCE_VIEW_DESC NullExpansionView() noexcept {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R8G8B8A8_UINT;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        return view;
    }

    class BoundMipCommands {
        friend class D3D12ImageDecoder;
        ID3D12GraphicsCommandList* list_;
        explicit BoundMipCommands(ID3D12GraphicsCommandList* list) noexcept : list_(list) {}

    public:
        void Dispatch(const GpuImageDecodePlan& plan, D3D12_GPU_VIRTUAL_ADDRESS source,
                      D3D12_GPU_DESCRIPTOR_HANDLE destination, D3D12_GPU_VIRTUAL_ADDRESS palette) const {
            list_->SetComputeRootShaderResourceView(0, source);
            list_->SetComputeRoot32BitConstants(1, 8, plan.constants.data(), 0);
            list_->SetComputeRootShaderResourceView(3, palette);
            list_->SetComputeRootDescriptorTable(2, destination);
            const auto [groups_x, groups_y] = plan.Workgroups();
            list_->Dispatch(groups_x, groups_y, 1);
        }
    };

    // Valid until the list is reset or another operation changes its compute
    // root signature or pipeline. Bind all shader inputs for every dispatch.
    BoundMipCommands BindMipCommands(ID3D12GraphicsCommandList* list,
                                     D3D12_GPU_DESCRIPTOR_HANDLE null_source = {}) const {
        if (expands_palette_ && !null_source.ptr)
            throw std::logic_error("Unified decode requires a valid null expansion SRV");
        list->SetComputeRootSignature(root_.Get());
        list->SetPipelineState(pipeline_.Get());
        if (expands_palette_) list->SetComputeRootDescriptorTable(4, null_source);
        return BoundMipCommands(list);
    }

    class BoundExpansionCommands {
        friend class D3D12ImageDecoder;
        ID3D12GraphicsCommandList* list_;
        explicit BoundExpansionCommands(ID3D12GraphicsCommandList* list) noexcept : list_(list) {}
    public:
        void Dispatch(uint32_t width, uint32_t height, uint32_t mapping,
                      D3D12_GPU_DESCRIPTOR_HANDLE source, D3D12_GPU_DESCRIPTOR_HANDLE destination) const {
            const std::array<uint32_t,8> constants{width,height,ExpandIndexedPalette,mapping,0,0,0,0};
            list_->SetComputeRoot32BitConstants(1, 8, constants.data(), 0);
            list_->SetComputeRootDescriptorTable(4, source);
            list_->SetComputeRootDescriptorTable(2, destination);
            list_->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
        }
    };

    BoundExpansionCommands BindExpansionCommands(ID3D12GraphicsCommandList* list,
                                                  D3D12_GPU_VIRTUAL_ADDRESS existing_upload) const {
        if (!expands_palette_ || !existing_upload)
            throw std::logic_error("Unified palette expansion requires an initialized decoder and live upload buffer");
        list->SetComputeRootSignature(root_.Get());
        list->SetPipelineState(pipeline_.Get());
        // Bind the unused raw inputs to real frame-owned storage. This route
        // reads only the integer SRV of the compact texture.
        list->SetComputeRootShaderResourceView(0, existing_upload);
        list->SetComputeRootShaderResourceView(3, existing_upload);
        return BoundExpansionCommands(list);
    }

    void Record(ID3D12GraphicsCommandList* list, const GpuImageDecodePlan& plan,
                D3D12_GPU_VIRTUAL_ADDRESS source, D3D12_GPU_DESCRIPTOR_HANDLE destination,
                D3D12_GPU_VIRTUAL_ADDRESS palette) const {
        BindMipCommands(list).Dispatch(plan, source, destination, palette);
    }
};
}
