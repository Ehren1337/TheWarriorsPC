// Normalize one span in an address model that is unit-stride within every
// 64MiB region. The Xbox physical aliases have this property. Check each region
// crossing, including both sides; matching outer endpoints alone is insufficient.
#pragma once
#include <cstdint>
#include <optional>
namespace temp_recomp {
template<class Address>
inline std::optional<uint32_t> Normalize64MiBAddressSpan(uint32_t address,uint32_t bytes,Address canonical) {
    const uint64_t end=uint64_t(address)+bytes;
    if(!bytes||end>UINT32_MAX)return {};
    const uint32_t first=canonical(address);
    if(uint64_t(first)+bytes>UINT32_MAX||canonical(uint32_t(end-1))!=first+bytes-1)return {};
    for(uint64_t boundary=(uint64_t(address)/0x4000000+1)*0x4000000;boundary<end;boundary+=0x4000000){
        const uint64_t mapped=uint64_t(first)+boundary-address;
        if(canonical(uint32_t(boundary))!=mapped||canonical(uint32_t(boundary-1))!=mapped-1)return {};
    }
    return first;
}
} // namespace temp_recomp
