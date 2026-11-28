// Native vertex-register updates. Borrowed storage; no source commands or GPU API.
#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
namespace temp_recomp {
using VertexAttributeRegisters=std::span<float,64>;
inline bool WriteVertexFloat2(VertexAttributeRegisters registers,uint32_t slot,uint32_t x,uint32_t y) {
    if(slot>=16)return false;
    const std::array<uint32_t,4> bits{x,y,0,0x3f800000};
    std::memcpy(registers.data()+slot*4,bits.data(),sizeof(bits));return true;
}
inline bool WriteVertexFloat4(VertexAttributeRegisters registers,uint32_t slot,
                             uint32_t x,uint32_t y,uint32_t z,uint32_t w) {
    if(slot>=16)return false;
    const std::array<uint32_t,4> bits{x,y,z,w};
    std::memcpy(registers.data()+slot*4,bits.data(),sizeof(bits));return true;
}
// Components occupy bits 0..7,8..15,16..23,24..31, respectively.
inline bool WriteVertexUnorm8(VertexAttributeRegisters registers,uint32_t slot,uint32_t components) {
    if(slot>=16)return false;
    for(unsigned c=0;c<4;++c)registers[slot*4+c]=((components>>(c*8))&255)/255.0f;
    return true;
}
// Each word holds two signed integers, without normalization. Every 16-bit
// integer is exactly representable in float, independent of rounding mode.
inline bool WriteVertexSint16x4Half(VertexAttributeRegisters registers,uint32_t slot,
                                  uint32_t half,uint32_t packed) {
    if(slot>=16||half>=2)return false;
    auto* pair=registers.data()+slot*4+half*2;
    pair[0]=float(std::bit_cast<int16_t>(uint16_t(packed)));
    pair[1]=float(std::bit_cast<int16_t>(uint16_t(packed>>16)));
    return true;
}
inline bool WriteVertexSint16x2(VertexAttributeRegisters registers,uint32_t slot,uint32_t xy) {
    if(!WriteVertexSint16x4Half(registers,slot,0,xy))return false;
    registers[slot*4+2]=0;registers[slot*4+3]=1;return true;
}
inline bool WriteVertexSint16x4(VertexAttributeRegisters registers,uint32_t slot,uint32_t xy,uint32_t zw) {
    if(slot>=16)return false;
    WriteVertexSint16x4Half(registers,slot,0,xy);
    WriteVertexSint16x4Half(registers,slot,1,zw);return true;
}
} // namespace temp_recomp
