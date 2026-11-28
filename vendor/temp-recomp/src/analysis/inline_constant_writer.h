// Conservative recognition of one x86 inline constant-writer instruction shape.
// No game addresses or original instruction payload. Recognition is not binding.
#pragma once
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
namespace temp_recomp {
struct InlineConstantWriter {
    uint32_t entry, cursor_address, threshold_address, make_space, large_reserve;
    static constexpr uint32_t code_bytes = 121;
    static constexpr uint32_t make_space_return_offset = 33;
    static constexpr uint32_t large_reserve_return_offset = 41;
};
inline uint32_t InlineWriterWord(std::span<const uint8_t> code, uint32_t offset) {
    return uint32_t(code[offset]) | uint32_t(code[offset+1])<<8 |
           uint32_t(code[offset+2])<<16 | uint32_t(code[offset+3])<<24;
}
// Only these five relocation fields vary. All control flow, operations, packet
// constants, registers, stack slots and return form remain in the fingerprint.
inline constexpr std::array<uint32_t,5> kInlineWriterRelocations{16,22,29,37,115};
static_assert(InlineConstantWriter::make_space_return_offset==kInlineWriterRelocations[2]+4);
inline std::optional<InlineConstantWriter> RecognizeInlineConstantWriter(
    std::span<const uint8_t> code, uint32_t entry, uint32_t cursor_address,
    uint32_t threshold_address, uint32_t make_space) {
    if(code.size()!=InlineConstantWriter::code_bytes ||
       entry>std::numeric_limits<uint32_t>::max()-InlineConstantWriter::code_bytes ||
       !cursor_address || !threshold_address || !make_space ||
       cursor_address==threshold_address) return {};
    uint64_t hash=14695981039346656037ull;
    for(uint32_t i=0;i<code.size();++i) {
        bool relocated=false;
        for(auto at:kInlineWriterRelocations) relocated|=i>=at && i-at<4;
        hash=(hash^(relocated?0:code[i]))*1099511628211ull;
    }
    // Same style of non-cryptographic structural fingerprint as library scanning.
    // Keep operand/dependency checks below; this is not an equivalence theorem.
    if(hash!=0x3f4315edc26a2af1ull ||
       InlineWriterWord(code,16)!=cursor_address ||
       InlineWriterWord(code,22)!=threshold_address ||
       InlineWriterWord(code,115)!=cursor_address ||
       entry+33u+InlineWriterWord(code,29)!=make_space) return {};
    return InlineConstantWriter{entry,cursor_address,threshold_address,make_space,
                                entry+41u+InlineWriterWord(code,37)};
}
} // namespace temp_recomp
