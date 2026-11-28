// Whole-body normalized identity plus the independently resolved device global.
// No title address or source instruction bytes are embedded.
#pragma once
#include <cstdint>
#include <limits>
#include <span>
namespace temp_recomp {
inline constexpr uint32_t kDeviceBusyQueryBytes=47;
inline bool RecognizeDeviceBusyQuery(std::span<const uint8_t>code,uint32_t entry,uint32_t device_global){
    if(code.size()!=kDeviceBusyQueryBytes||entry>UINT32_MAX-kDeviceBusyQueryBytes||device_global<0x10000||device_global>UINT32_MAX-4)return false;
    uint32_t found=uint32_t(code[1])|uint32_t(code[2])<<8|uint32_t(code[3])<<16|uint32_t(code[4])<<24;
    if(found!=device_global)return false;
    uint64_t hash=14695981039346656037ull;
    for(uint32_t i=0;i<code.size();++i)hash=(hash^((i>=1&&i<5)?0:code[i]))*1099511628211ull;
    return hash==0x6447c611450135c3ull;
}
}
