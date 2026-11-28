// Relocated CPU allocator metadata from the recognized XDK 5849 release routine.
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace xdk {
struct PixelShaderRelease5849{uint32_t function=0,tag=0;};
inline PixelShaderRelease5849 ReadPixelShaderRelease5849(std::span<const uint8_t>code,uint32_t entry){
    if(code.size()<0x1d)throw std::invalid_argument("Truncated native pixel-shader release metadata");
    constexpr uint8_t prefix[]={0x8b,0x44,0x24,0x04,0xff,0x08,0x75,0x12,0x8b,0x48,0x04,0x85,0xc9,0x74,0x0b,0x68};
    if(std::memcmp(code.data(),prefix,sizeof(prefix))||code[0x14]!=0x50||code[0x15]!=0xe8||code[0x1a]!=0xc2||code[0x1b]!=4||code[0x1c]!=0)
        throw std::invalid_argument("Unsupported native pixel-shader release routine");
    int32_t displacement;PixelShaderRelease5849 result;std::memcpy(&result.tag,code.data()+0x10,4);std::memcpy(&displacement,code.data()+0x16,4);
    const int64_t function=int64_t(entry)+0x1a+displacement;
    if(entry<0x10000||uint64_t(entry)+0x1d>UINT32_MAX||function<0x10000||function>UINT32_MAX)throw std::invalid_argument("Invalid native pixel-shader allocator target");
    result.function=uint32_t(function);return result;
}
} // namespace xdk
