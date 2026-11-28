// Structural recognition of a complete, straight-line x86 presentation tail.
// No game addresses or original instruction payload are shipped here.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
namespace temp_recomp {
struct PresentationSetupTail {
    uint32_t begin,end,count_offset;
    static constexpr uint32_t code_bytes=46,packet_begin=6,packet_end=29;
};
inline std::optional<PresentationSetupTail> RecognizePresentationSetupTail(
    std::span<const uint8_t> code,uint32_t begin,uint32_t count_offset) {
    if(code.size()!=PresentationSetupTail::code_bytes ||
       uint64_t(begin)+code.size()>UINT32_MAX || !count_offset)return {};
    uint64_t hash=14695981039346656037ull;
    for(uint32_t i=0;i<code.size();++i)hash=(hash^((i>=2&&i<6)?0:code[i]))*1099511628211ull;
    const uint32_t field=uint32_t(code[2])|uint32_t(code[3])<<8|uint32_t(code[4])<<16|uint32_t(code[5])<<24;
    if(hash!=0x5e8ef48ab26425cfull || field!=count_offset)return {};
    return PresentationSetupTail{begin,begin+PresentationSetupTail::code_bytes,count_offset};
}
} // namespace temp_recomp
