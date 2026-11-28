// Extracted from vendor/xbox-xbe-recomp/runtime/gpu/vertex_layout.h.
// The existing license terms for this implementation carry forward.
// Source-independent vertex layout and storage. No guest handles or GPU encodings.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <stdexcept>
namespace gpu {
enum class VertexFormat:uint8_t {
    None,Float1,Float2,Float3,Float4,FloatXYW,Bgra8Unorm,
    Snorm16x1,Snorm16x2,Snorm16x3,Snorm16x4,
    Unorm8x1,Unorm8x2,Unorm8x3,Unorm8x4,
    Sint16x1,Sint16x2,Sint16x3,Sint16x4,Snorm111110
};
struct VertexAttribute {int32_t stream=-1;uint32_t offset=0;VertexFormat type=VertexFormat::None;};
struct VertexLayoutDescription {
    std::array<VertexAttribute,16> inputs{};
    std::array<uint32_t,16> stream_stride{};
    bool pretransformed=false;
};
// All constructors validate. No mutable description or producer alias escapes.
// The enclosing published VertexShader must also stay immutable until consumed.
class VertexLayout {
    const VertexLayoutDescription description_;
    // Immutable classification replaces repeated full-descriptor comparisons.
    const uint32_t packed_float4_;
    static uint32_t ClassifyPackedFloat4(const VertexLayoutDescription& d) noexcept {
        if(d.pretransformed)return 0;
        for(unsigned i=1;i<16;++i)if(d.stream_stride[i])return 0;
        uint32_t mask=0,offset=0;
        for(unsigned i=0;i<16;++i){
            const auto&a=d.inputs[i];
            if(a.stream==-1&&a.offset==0&&a.type==VertexFormat::None)continue;
            if(a.stream!=0||a.offset!=offset||a.type!=VertexFormat::Float4)return 0;
            mask|=1u<<i;offset+=16;
        }
        return d.stream_stride[0]==offset?0x10000u|mask:0;
    }
public:
    explicit VertexLayout(VertexLayoutDescription description):description_(description),packed_float4_(ClassifyPackedFloat4(description)){
        for(const auto&a:description.inputs){
            if(uint32_t(a.type)>uint32_t(VertexFormat::Snorm111110)||a.stream < -1||a.stream>15||
               (a.type!=VertexFormat::None&&a.stream<0))throw std::invalid_argument("Invalid native vertex layout");
        }
    }
    const VertexLayoutDescription& Description()const noexcept{return description_;}
    bool MatchesPackedFloat4(uint16_t mask)const noexcept{return packed_float4_==(0x10000u|mask);}
};
inline std::shared_ptr<const VertexLayout> CreateVertexLayout(VertexLayoutDescription description){
    return std::make_shared<const VertexLayout>(description);
}
enum class VertexStorage:uint8_t {None,Float,FloatXYW,Bgra8Unorm,Snorm16,Unorm8,Sint16,Snorm111110};
struct VertexStorageInfo{VertexStorage storage;uint8_t components,bytes;};
constexpr VertexStorageInfo StorageOf(VertexFormat type){
    unsigned t=unsigned(type);
    if(t>=unsigned(VertexFormat::Float1)&&t<=unsigned(VertexFormat::Float4)){auto n=uint8_t(t-unsigned(VertexFormat::Float1)+1);return{VertexStorage::Float,n,uint8_t(n*4)};}
    if(type==VertexFormat::FloatXYW)return{VertexStorage::FloatXYW,3,12};
    if(type==VertexFormat::Bgra8Unorm)return{VertexStorage::Bgra8Unorm,4,4};
    if(t>=unsigned(VertexFormat::Snorm16x1)&&t<=unsigned(VertexFormat::Snorm16x4)){auto n=uint8_t(t-unsigned(VertexFormat::Snorm16x1)+1);return{VertexStorage::Snorm16,n,uint8_t(n*2)};}
    if(t>=unsigned(VertexFormat::Unorm8x1)&&t<=unsigned(VertexFormat::Unorm8x4)){auto n=uint8_t(t-unsigned(VertexFormat::Unorm8x1)+1);return{VertexStorage::Unorm8,n,n};}
    if(t>=unsigned(VertexFormat::Sint16x1)&&t<=unsigned(VertexFormat::Sint16x4)){auto n=uint8_t(t-unsigned(VertexFormat::Sint16x1)+1);return{VertexStorage::Sint16,n,uint8_t(n*2)};}
    if(type==VertexFormat::Snorm111110)return{VertexStorage::Snorm111110,3,4};
    return{VertexStorage::None,0,0};
}
} // namespace gpu
