// Extracted from XboxXBERecomp runtime/gpu/vertex_layout.h.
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
    // The low bits are the declared registers. One separate bit records the
    // packed float4 classification in the same word as before.
    const uint32_t input_flags_;
    static constexpr uint32_t packed_flag = 0x10000u;

    static uint32_t ValidateInputs(const VertexLayoutDescription& description) {
        bool packed = !description.pretransformed;
        for (unsigned stream = 1; stream < 16; ++stream)
            packed &= description.stream_stride[stream] == 0;

        uint32_t active = 0;
        uint32_t offset = 0;
        for (unsigned i = 0; i < description.inputs.size(); ++i) {
            const auto& input = description.inputs[i];
            const bool declared = input.type != VertexFormat::None;
            if (uint32_t(input.type) > uint32_t(VertexFormat::Snorm111110) ||
                input.stream < -1 || input.stream > 15 || (declared && input.stream < 0))
                throw std::invalid_argument("Invalid native vertex layout");
            if (declared) active |= 1u << i;
            if (packed && (declared || input.stream != -1 || input.offset != 0)) {
                packed = input.stream == 0 && input.offset == offset && input.type == VertexFormat::Float4;
                offset += 16;
            }
        }
        return active | ((packed && description.stream_stride[0] == offset) ? packed_flag : 0u);
    }
public:
    explicit VertexLayout(VertexLayoutDescription description)
        : description_(description), input_flags_(ValidateInputs(description_)) {}
    const VertexLayoutDescription& Description() const noexcept { return description_; }
    uint16_t DeclaredRegisters() const noexcept { return uint16_t(input_flags_); }
    bool MatchesPackedFloat4(uint16_t mask) const noexcept { return input_flags_ == (packed_flag | mask); }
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
