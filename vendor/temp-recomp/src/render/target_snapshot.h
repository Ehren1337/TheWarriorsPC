// Lossless native target transfer. Depth plane encoding is D3D12's copy layout.
// Carried forward from temp-recomp's bundled XboxXBERecomp integration under MIT.
// See vendor/licenses/XboxXBERecomp/LICENSE for the existing notice and terms.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>
namespace temp_recomp {
enum class TargetDataFormat:uint8_t {Bgra8,Rgba16Float,Rgba32Float,Depth24Stencil8,Depth32Float,Depth32FloatStencil8};
inline constexpr bool IsFloatingDepthSnapshot(TargetDataFormat format) {
    return format == TargetDataFormat::Depth32Float || format == TargetDataFormat::Depth32FloatStencil8;
}
inline constexpr bool IsDepthSnapshot(TargetDataFormat format) {
    return format == TargetDataFormat::Depth24Stencil8 || IsFloatingDepthSnapshot(format);
}
struct TargetSnapshotDescription {
    uint32_t logical_width=0,logical_height=0,width=0,height=0;
    float offset_x=0;
    TargetDataFormat format=TargetDataFormat::Bgra8;
    bool operator==(const TargetSnapshotDescription&)const=default;
};
class TargetSnapshot {
    TargetSnapshotDescription description_;
    std::array<std::vector<uint8_t>,2>planes_;
    size_t bytes_=0;
public:
    static constexpr size_t DefaultLimit=64u*1024*1024;
    static std::array<size_t,2> PlaneBytes(const TargetSnapshotDescription&d){
        if(!d.logical_width||!d.logical_height||d.logical_width>=16384||d.logical_height>=16384||!d.width||!d.height||d.width>16384||d.height>16384||!std::isfinite(d.offset_x)||d.offset_x<0||d.format>TargetDataFormat::Depth32FloatStencil8)
            throw std::invalid_argument("Invalid native target snapshot description");
        const size_t unit=d.format==TargetDataFormat::Rgba16Float?8:d.format==TargetDataFormat::Rgba32Float?16:4;
        if(size_t(d.width)>SIZE_MAX/d.height||size_t(d.width)*d.height>SIZE_MAX/unit)throw std::length_error("Target snapshot size overflow");
        const bool stencil = d.format == TargetDataFormat::Depth24Stencil8 || d.format == TargetDataFormat::Depth32FloatStencil8;
        const size_t pixels = size_t(d.width) * d.height;
        return {pixels * unit, stencil ? pixels : 0};
    }
    TargetSnapshot(TargetSnapshotDescription description,std::array<std::vector<uint8_t>,2>planes,size_t limit=DefaultLimit):description_(description){
        const auto sizes=PlaneBytes(description);
        for(size_t i=0;i<2;++i){if(planes[i].size()!=sizes[i])throw std::invalid_argument("Incomplete native target snapshot plane");if(sizes[i]>limit||bytes_>limit-sizes[i])throw std::length_error("Native target snapshot byte limit");bytes_+=sizes[i];}
        planes_=std::move(planes);
    }
    TargetSnapshot(const TargetSnapshot&)=delete;TargetSnapshot&operator=(const TargetSnapshot&)=delete;
    TargetSnapshot(TargetSnapshot&&)=delete;TargetSnapshot&operator=(TargetSnapshot&&)=delete;
    const TargetSnapshotDescription& Description()const noexcept{return description_;}
    std::span<const uint8_t> Plane(size_t i)const{return planes_.at(i);}
    size_t Bytes()const noexcept{return bytes_;}
};
} // namespace temp_recomp
