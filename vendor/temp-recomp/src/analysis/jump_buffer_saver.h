// Recognize the core register/stack/return record of MSVC's VC20 jump buffer.
// Recognition adds continuation metadata only. Original instructions still run.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
namespace temp_recomp {
inline constexpr uint32_t kJumpBufferSaverBytes=123;
inline bool IsJumpBufferSaverRecord(std::span<const uint8_t> code){
    constexpr std::array<uint8_t,38> prefix{
        0x8b,0x54,0x24,0x04,0x89,0x2a,0x89,0x5a,0x04,0x89,0x7a,0x08,
        0x89,0x72,0x0c,0x89,0x62,0x10,0x8b,0x04,0x24,0x89,0x42,0x14,
        0xc7,0x42,0x20,0x30,0x32,0x43,0x56,0xc7,0x42,0x24,0,0,0,0};
    return code.size()==kJumpBufferSaverBytes&&std::equal(prefix.begin(),prefix.end(),code.begin())&&
        code[120]==0x2b&&code[121]==0xc0&&code[122]==0xc3;
}
} // namespace temp_recomp
