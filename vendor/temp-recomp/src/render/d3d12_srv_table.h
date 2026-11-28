// One immutable four-view table, valid only within the caller's descriptor epoch.
// No Xbox state, shader generation, allocations or texture-content assumptions.
#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <bit>
#include <cstdint>

namespace temp_recomp {
using SrvKey = std::array<uint32_t, 10>;
inline bool MakeSrvKey(const D3D12_SHADER_RESOURCE_VIEW_DESC& d, SrvKey& k) {
    k = {};
    k[0] = static_cast<uint32_t>(d.Format); k[1] = d.ViewDimension; k[2] = d.Shader4ComponentMapping;
    auto lod = [](float v) { return std::bit_cast<uint32_t>(v); };
    switch (d.ViewDimension) {
    case D3D12_SRV_DIMENSION_BUFFER:
        k[3]=uint32_t(d.Buffer.FirstElement);k[4]=uint32_t(d.Buffer.FirstElement>>32);
        k[5]=d.Buffer.NumElements;k[6]=d.Buffer.StructureByteStride;k[7]=d.Buffer.Flags;break;
    case D3D12_SRV_DIMENSION_TEXTURE1D:
        k[3]=d.Texture1D.MostDetailedMip;k[4]=d.Texture1D.MipLevels;k[5]=lod(d.Texture1D.ResourceMinLODClamp);break;
    case D3D12_SRV_DIMENSION_TEXTURE1DARRAY:
        k[3]=d.Texture1DArray.MostDetailedMip;k[4]=d.Texture1DArray.MipLevels;
        k[5]=d.Texture1DArray.FirstArraySlice;k[6]=d.Texture1DArray.ArraySize;k[7]=lod(d.Texture1DArray.ResourceMinLODClamp);break;
    case D3D12_SRV_DIMENSION_TEXTURE2D:
        k[3]=d.Texture2D.MostDetailedMip;k[4]=d.Texture2D.MipLevels;
        k[5]=d.Texture2D.PlaneSlice;k[6]=lod(d.Texture2D.ResourceMinLODClamp);break;
    case D3D12_SRV_DIMENSION_TEXTURE2DARRAY:
        k[3]=d.Texture2DArray.MostDetailedMip;k[4]=d.Texture2DArray.MipLevels;
        k[5]=d.Texture2DArray.FirstArraySlice;k[6]=d.Texture2DArray.ArraySize;
        k[7]=d.Texture2DArray.PlaneSlice;k[8]=lod(d.Texture2DArray.ResourceMinLODClamp);break;
    case D3D12_SRV_DIMENSION_TEXTURE2DMS: break; // no view-specific fields
    case D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY:
        k[3]=d.Texture2DMSArray.FirstArraySlice;k[4]=d.Texture2DMSArray.ArraySize;break;
    case D3D12_SRV_DIMENSION_TEXTURE3D:
        k[3]=d.Texture3D.MostDetailedMip;k[4]=d.Texture3D.MipLevels;k[5]=lod(d.Texture3D.ResourceMinLODClamp);break;
    case D3D12_SRV_DIMENSION_TEXTURECUBE:
        k[3]=d.TextureCube.MostDetailedMip;k[4]=d.TextureCube.MipLevels;k[5]=lod(d.TextureCube.ResourceMinLODClamp);break;
    case D3D12_SRV_DIMENSION_TEXTURECUBEARRAY:
        k[3]=d.TextureCubeArray.MostDetailedMip;k[4]=d.TextureCubeArray.MipLevels;
        k[5]=d.TextureCubeArray.First2DArrayFace;k[6]=d.TextureCubeArray.NumCubes;k[7]=lod(d.TextureCubeArray.ResourceMinLODClamp);break;
    case D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE:
        k[3]=uint32_t(d.RaytracingAccelerationStructure.Location);
        k[4]=uint32_t(d.RaytracingAccelerationStructure.Location>>32);break;
    default: return false; // unsupported descriptors still take the original creation path
    }
    return true;
}

class D3D12SrvTable {
public:
    struct Result { uint32_t slot; bool reused; };
    void Invalidate() {
        valid_ = false;
        for (auto& resource : resources_) resource.Reset();
    }
    // Caller must invalidate on command-list reset and any descriptor-heap overwrite.
    // Resource transitions, content uploads and root-table binding remain the caller's work.
    template<class Allocate, class Handle>
    Result GetOrCreate(ID3D12Device* device, ID3D12Resource* const* resources,
                       const D3D12_SHADER_RESOURCE_VIEW_DESC* views, bool enabled,
                       Allocate allocate, Handle handle) {
        const auto create = [&]() {
            const uint32_t slot = allocate(4);
            for (unsigned i=0;i<4;++i) device->CreateShaderResourceView(resources[i],views+i,handle(slot+i));
            return Result{slot,false};
        };
        if (!enabled) { if (valid_) Invalidate(); return create(); }
        std::array<SrvKey, 4> keys{};
        bool cacheable = true;
        for (unsigned i=0;i<4;++i) cacheable = MakeSrvKey(views[i],keys[i]) && cacheable;
        if (cacheable && valid_ && keys == keys_) {
            bool same = true;
            for (unsigned i=0;i<4;++i) same = same && resources[i] == resources_[i].Get();
            if (same) return {slot_,true};
        }
        const auto result = create();
        if (cacheable) {
            keys_ = keys;
            for (unsigned i=0;i<4;++i) resources_[i] = resources[i];
            slot_ = result.slot; valid_ = true;
        } else Invalidate();
        return result;
    }
    // Native creation policy injection;existing public reference body above is
    // retained unchanged for differential checks and explicit native selection.
    template<class Create>
    Result GetOrCreateWith(ID3D12Resource*const*resources,const D3D12_SHADER_RESOURCE_VIEW_DESC*views,bool enabled,Create create){
        if(!enabled){if(valid_)Invalidate();return create();}
        std::array<SrvKey,4>keys{};bool cacheable=true;
        for(unsigned i=0;i<4;++i)cacheable=MakeSrvKey(views[i],keys[i])&&cacheable;
        if(cacheable&&valid_&&keys==keys_){bool same=true;for(unsigned i=0;i<4;++i)same=same&&resources[i]==resources_[i].Get();if(same)return {slot_,true};}
        const auto result=create();
        if(cacheable){keys_=keys;for(unsigned i=0;i<4;++i)resources_[i]=resources[i];slot_=result.slot;valid_=true;}else Invalidate();
        return result;
    }
private:
    std::array<SrvKey,4> keys_{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>,4> resources_;
    uint32_t slot_ = 0;
    bool valid_ = false;
};
}
