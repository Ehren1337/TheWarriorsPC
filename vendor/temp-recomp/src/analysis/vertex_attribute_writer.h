// Strict structural recognition; no original bytes or title addresses shipped.
#pragma once
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
namespace temp_recomp {
enum class VertexAttributeWriterKind : unsigned { Float2, Float4, Bytes4, Color };
struct VertexAttributeWriterShape {
    VertexAttributeWriterKind kind;
    uint32_t code_bytes, refill_operand, return_stack_bytes;
    uint64_t fingerprint;
    const char* symbol;
};
inline constexpr std::array<VertexAttributeWriterShape,4> kVertexAttributeWriterShapes{{
    {VertexAttributeWriterKind::Float2,55,15,12,0xf0d18d54abc32982ull,"TEMP_InlineVertexAttribute2f"},
    {VertexAttributeWriterKind::Float4,89,15,20,0x057afcde27c2fb50ull,"TEMP_InlineVertexAttribute4f"},
    {VertexAttributeWriterKind::Bytes4,74,15,20,0xf891e4fd719a452aull,"TEMP_InlineVertexAttribute4ub"},
    {VertexAttributeWriterKind::Color,76,16,8,0x54db0f9a2f8a29b7ull,"TEMP_InlineVertexAttributeColor"}
}};
struct VertexAttributeWriter {
    VertexAttributeWriterKind kind;
    uint32_t entry,device_pointer,make_space,make_space_return;
};
inline uint32_t VertexWriterWord(std::span<const uint8_t> code,uint32_t at) {
    return uint32_t(code[at])|uint32_t(code[at+1])<<8|uint32_t(code[at+2])<<16|uint32_t(code[at+3])<<24;
}
inline std::optional<VertexAttributeWriter> RecognizeVertexAttributeWriter(
    std::span<const uint8_t> code,uint32_t entry,uint32_t device_pointer,uint32_t make_space,
    const VertexAttributeWriterShape& shape) {
    if(code.size()!=shape.code_bytes || !device_pointer || !make_space ||
       entry>std::numeric_limits<uint32_t>::max()-shape.code_bytes) return {};
    uint64_t hash=14695981039346656037ull;
    for(uint32_t i=0;i<code.size();++i) {
        const bool relocated=(i>=3&&i<7)||(i>=shape.refill_operand&&i<shape.refill_operand+4);
        hash=(hash^(relocated?0:code[i]))*1099511628211ull;
    }
    // Both operand dependencies are checked, not masked into a weak match.
    if(hash!=shape.fingerprint || VertexWriterWord(code,3)!=device_pointer ||
       entry+shape.refill_operand+4+VertexWriterWord(code,shape.refill_operand)!=make_space) return {};
    return VertexAttributeWriter{shape.kind,entry,device_pointer,make_space,entry+shape.refill_operand+4};
}
} // namespace temp_recomp
