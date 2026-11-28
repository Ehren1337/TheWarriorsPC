#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace temp_recomp {
struct XppTypeTable { uint32_t begin, end; };
// Complete 5849 XInputOpen type-lookup leaf. Only the two relocated table
// addresses vary. Its caller must independently match the SDK fingerprint.
inline std::optional<XppTypeTable> RecognizeXppTypeLookup(std::span<const uint8_t> code) {
    constexpr std::array<uint8_t,43> body = {
        0xb8,0,0,0,0,0x56,0x8b,0xd0,0xbe,0,0,0,0,0x3b,0xd6,0x73,0x12,
        0x8b,0x10,0x85,0xd2,0x74,0x05,0x39,0x4a,0x04,0x74,0x0b,
        0x83,0xc0,0x04,0x3b,0xc6,0x72,0xee,0x33,0xc0,0x5e,0xc3,0x8b,0,0x5e,0xc3};
    if (code.size() != body.size()) return {};
    for (size_t i=0;i<body.size();++i)
        if (!(i>=1&&i<5) && !(i>=9&&i<13) && code[i]!=body[i]) return {};
    const auto word=[&](size_t at) {
        uint32_t value=0;
        for(unsigned i=0;i<4;++i)value|=uint32_t(code[at+i])<<(i*8);
        return value;
    };
    const uint32_t begin=word(1),end=word(9);
    if (begin<0x10000 || (begin|end)&3 || end<=begin || uint64_t(end)-begin>256) return {};
    return XppTypeTable{begin,end};
}
}
