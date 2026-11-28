// Recognition metadata for the full existing-storage reservation companion.
// No game addresses or original instruction payload are embedded.
#pragma once
#include "inline_constant_writer.h"
namespace temp_recomp {
struct InlineConstantReserve {
    uint32_t entry,device_cell,size_cell,requested_space;
    static constexpr uint32_t code_bytes=68;
};
inline constexpr std::array<uint32_t,3> kInlineReserveRelocations{2,30,60};
inline std::optional<InlineConstantReserve> RecognizeInlineConstantReserve(
    std::span<const uint8_t> code,uint32_t entry,uint32_t device_cell,uint32_t requested_space) {
    if(code.size()!=InlineConstantReserve::code_bytes ||
       entry>UINT32_MAX-InlineConstantReserve::code_bytes ||
       device_cell<0x10000 || device_cell>UINT32_MAX-4 || requested_space<0x10000)return {};
    uint64_t hash=14695981039346656037ull;
    for(uint32_t i=0;i<code.size();++i){
        bool relocated=false;for(auto at:kInlineReserveRelocations)relocated|=i>=at && i-at<4;
        hash=(hash^(relocated?0:code[i]))*1099511628211ull;
    }
    const uint32_t size_cell=InlineWriterWord(code,30);
    if(hash!=0xdccb06d0a2df5503ull || InlineWriterWord(code,2)!=device_cell ||
       entry+64u+InlineWriterWord(code,60)!=requested_space ||
       size_cell<0x10000 || size_cell>UINT32_MAX-4 || size_cell==device_cell)return {};
    return InlineConstantReserve{entry,device_cell,size_cell,requested_space};
}
} // namespace temp_recomp
