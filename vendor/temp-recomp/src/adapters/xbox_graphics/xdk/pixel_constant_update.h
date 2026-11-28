// XDK 5849 scalar-to-packed-colour contract. No source GPU command output.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <xmmintrin.h>
#if !defined(__SSE__) || !(defined(__clang__) || defined(__GNUC__))
#error Native XDK pixel constant packing requires the supported Clang/GNU x86 SSE backend.
#endif
namespace xdk {
inline uint32_t PackPixelConstant5849(std::span<const uint32_t,4>bits){
    __m128 value;std::memcpy(&value,bits.data(),16);
    const auto upper=_mm_set1_ps(1.f),lower=_mm_setzero_ps(),scale=_mm_set1_ps(255.f);
    __asm__ volatile("minps %1,%0":"+x"(value):"xm"(upper):"memory");
    __asm__ volatile("maxps %1,%0":"+x"(value):"xm"(lower):"memory");
    __asm__ volatile("mulps %1,%0":"+x"(value):"xm"(scale):"memory");
    auto convert=[](__m128 lane){int32_t v;__asm__ volatile("cvtss2si %1,%0":"=r"(v):"x"(lane):"memory");return uint32_t(v);};
    const auto r=convert(value);value=_mm_shuffle_ps(value,value,0x39);
    const auto g=convert(value);value=_mm_shuffle_ps(value,value,0x39);
    const auto b=convert(value);value=_mm_shuffle_ps(value,value,0x39);
    return r<<16|g<<8|b|convert(value)<<24;
}
struct PixelConstantMetadata5849{uint32_t cache_offset;std::array<uint32_t,3>tables;};
inline PixelConstantMetadata5849 ReadPixelConstantMetadata5849(std::span<const uint8_t>code,uint32_t device_bytes){
    if(code.size()<0x93)throw std::invalid_argument("Unsupported native pixel-constant cache metadata");
    // The reviewed register-input LTCG variant moves the same packing/cache
    // sequence earlier. The scanner verifies the complete relocated library body;
    // independently require its argument transfer and shader-load shape here.
    const auto matches=[&](unsigned at,std::initializer_list<uint8_t>bytes){
        for(auto value:bytes)if(code[at++]!=value)return false;return true;
    };
    unsigned arithmetic=0x46,cache=0x8c;
    if(matches(0,{0x55,0x8b,0xec,0x83,0xec,0x10,0x85,0xc0,0x8b,0x15})&&
       matches(0xe,{0x57,0x8b,0xf9,0x8b,0x8a,0x84,0x07,0,0,0x8b,0x49,0x08})&&
       matches(0x31,{0x8b,0x45,0x08,0x0f,0x10,0})){
        arithmetic=0x37;cache=0x7d;
    }
    if(!matches(cache,{0x89,0xb4,0xba}))
        throw std::invalid_argument("Unsupported native pixel-constant cache metadata");
    PixelConstantMetadata5849 result;std::memcpy(&result.cache_offset,code.data()+cache+3,4);
    if(device_bytes<32||(result.cache_offset&3)||result.cache_offset>device_bytes-32)
        throw std::invalid_argument("Invalid native pixel-constant cache field");
    constexpr uint8_t operations[]={0x5d,0x5f,0x59};
    for(unsigned i=0;i<3;++i){const auto at=arithmetic+i*7;
        if(code[at]!=0x0f||code[at+1]!=operations[i]||code[at+2]!=5)throw std::invalid_argument("Unsupported native pixel-constant arithmetic metadata");
        std::memcpy(&result.tables[i],code.data()+at+3,4);
        if((result.tables[i]&3)||result.tables[i]<0x10000||uint64_t(result.tables[i])+16>UINT32_MAX)throw std::invalid_argument("Invalid native pixel-constant table span");
    }
    return result;
}
} // namespace xdk
