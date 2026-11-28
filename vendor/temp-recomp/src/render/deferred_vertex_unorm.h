// Exact positive byte/255 float bits without touching host FP status.
#pragma once
#include "vertex_attributes.h"
namespace temp_recomp {
namespace deferred_unorm_detail {
constexpr uint32_t FloorBits(uint32_t value){
    if(!value)return 0;
    int exponent=0;uint64_t numerator=value;
    while(numerator<255){numerator*=2;--exponent;}
    const uint32_t significand=uint32_t((numerator<<23)/255);
    return (uint32_t(exponent+127)<<23)|(significand&0x7fffff);
}
inline constexpr auto floor_bits=[] {
    std::array<uint32_t,256>out{};
    for(unsigned value=0;value<out.size();++value)out[value]=FloorBits(value);
    return out;
}();
static_assert(floor_bits[0]==0&&floor_bits[1]==0x3b808080&&floor_bits[255]==0x3f800000);
} // namespace deferred_unorm_detail
struct DeferredVertexUnormResult {bool accepted;uint32_t fp_status;};
inline DeferredVertexUnormResult WriteVertexUnorm8Deferred(VertexAttributeRegisters registers,uint32_t slot,uint32_t components,uint32_t control){
    // Caller defers status until the original parser boundary. Unmasked
    // exceptions require trap semantics and cannot use this operation.
    if(slot>=16||(control&0xffff0000u)||(control&0x1f80)!=0x1f80)return {false,0};
    // For 1..254, normalizing value/255 leaves an even numerator in [256,508].
    // Since 2^23 mod255=128, its division remainder is numerator/2 in[128,254].
    // Nearest-even therefore chooses the upper float, as round-up does.
    // Positive round-down and toward-zero choose the lower float. FTZ/DAZ do
    // not affect these normal results. Only precision can be newly raised.
    // Cache both positive rounding results and carry inexact in the unused sign
    // bit. No host FP operations or runtime initialization are required.
    static constexpr auto prepared=[] {
        std::array<std::array<uint32_t,256>,2> out{};
        for(unsigned mode=0;mode<2;++mode)for(unsigned value=0;value<256;++value){
            const bool inexact=value&&value!=255;
            out[mode][value]=deferred_unorm_detail::floor_bits[value]+uint32_t(mode==0&&inexact)|(inexact?0x80000000u:0);
        }return out;
    }();
    const auto&table=prepared[(control>>13)&1];std::array<uint32_t,4> bits{};uint32_t marker=0;
    for(unsigned c=0;c<4;++c){const auto word=table[(components>>(c*8))&255];marker|=word;bits[c]=word&0x7fffffffu;}
    std::memcpy(registers.data()+slot*4,bits.data(),sizeof(bits));return {true,(marker>>26)&0x20};
}
} // namespace temp_recomp
