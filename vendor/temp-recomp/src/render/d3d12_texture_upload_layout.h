#pragma once
#include <d3d12.h>
#include <array>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <cstring>

namespace temp_recomp {
inline bool TextureUploadLayoutsEnabled(const char*value){
    if(!value||!std::strcmp(value,"1"))return true;
    if(!std::strcmp(value,"0"))return false;
    throw std::invalid_argument("TEMP_RECOMP_TEXTURE_UPLOAD_LAYOUTS must be0or1");
}
// A bounded, synchronous plan; no persistent cache or resource ownership.
struct TextureUploadLayout {
    static constexpr unsigned MaxSubresources=90;
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT,MaxSubresources> footprints;
    std::array<UINT,MaxSubresources> rows;
    std::array<UINT64,MaxSubresources> row_bytes;
    unsigned count=0;
    uint64_t bytes=0;
};
inline bool PrepareTextureUploadLayout(ID3D12Device*device,const D3D12_RESOURCE_DESC&description,unsigned count,TextureUploadLayout&out){
    out.count=0;out.bytes=0;
    if(!device||!count||count>out.MaxSubresources||description.SampleDesc.Count!=1)return false;
    switch(description.Format){
    case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_R16_UNORM:case DXGI_FORMAT_R32_FLOAT:break;
    default:return false;
    }
    UINT64 total=0;device->GetCopyableFootprints(&description,0,count,0,out.footprints.data(),out.rows.data(),out.row_bytes.data(),&total);
    if(!total||total==UINT64_MAX)return false;
    uint64_t previous_end=0;
    for(unsigned i=0;i<count;++i){
        const auto&f=out.footprints[i];const uint64_t row=out.row_bytes[i],rows=out.rows[i],depth=f.Footprint.Depth,pitch=f.Footprint.RowPitch;
        if(!row||!rows||!depth||row>pitch||pitch%D3D12_TEXTURE_DATA_PITCH_ALIGNMENT||f.Offset%D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT||f.Offset<previous_end||f.Offset>total)return false;
        if(rows>UINT64_MAX/depth)return false;
        const uint64_t n=rows*depth;
        if(n-1>(UINT64_MAX-row)/pitch)return false;
        const uint64_t extent=(n-1)*pitch+row;
        if(extent>total-f.Offset)return false;
        previous_end=f.Offset+extent;
    }
    out.count=count;out.bytes=total;return true;
}
} // namespace temp_recomp
