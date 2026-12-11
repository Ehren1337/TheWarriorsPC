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
// A register-file saver that returns: pushad, pushfd, then the ten words it pushed and its return address copied to
// the buffer its argument names, popfd, popad, ret. A later restore returns to its caller again with that stack.
inline constexpr uint32_t kRegisterFileSaverBytes=77;
inline bool IsRegisterFileSaver(std::span<const uint8_t> code){
    if(code.size()!=kRegisterFileSaverBytes)return false;
    constexpr std::array<uint8_t,11> head{0x60,0x9c,0x8b,0x44,0x24,0x28,0x8b,0x0c,0x24,0x89,0x08};
    if(!std::equal(head.begin(),head.end(),code.begin()))return false;
    for(uint32_t word=1;word<10;++word){
        const uint8_t* at=code.data()+head.size()+(word-1)*7;
        const uint8_t offset=uint8_t(word*4);
        if(at[0]!=0x8b||at[1]!=0x4c||at[2]!=0x24||at[3]!=offset||at[4]!=0x89||at[5]!=0x48||at[6]!=offset)return false;
    }
    return code[74]==0x9d&&code[75]==0x61&&code[76]==0xc3;
}

// A context-switch saver of a coroutine that copies its stack: pushf, pushad, the SEH head pushed, esp stored to a
// fixed word. It does not return; the scheduler later puts the stack back and returns from it with popf.
inline constexpr uint32_t kContextSwitchSaverBytes=16;
inline bool IsContextSwitchSaver(std::span<const uint8_t> code){
    constexpr std::array<uint8_t,12> head{0x66,0x9c,0x60,0x64,0xa1,0,0,0,0,0x50,0x89,0x25};
    return code.size()==kContextSwitchSaverBytes&&std::equal(head.begin(),head.end(),code.begin());
}
} // namespace temp_recomp
