#pragma once

#include <limits>
#include <optional>

#include "signed_vertex_quantization_recognition.h"
#include "unit_remainder_recognition.h"

namespace temp_recomp {

// The decoded layout is a prerequisite for a replacement. The live function
// pointer, strides, metadata, source lifetime and writes still need runtime
// admission.
struct PackedVertexBatchPlan {
    static constexpr uint32_t vertex_bytes = 158, uv_bytes = 89;
    uint32_t begin;
    uint32_t call;
    uint32_t resume;
    uint32_t vertex;
    uint32_t uv;
    uint32_t head, normal, truncate, remainder_entry;
    uint32_t call_return, normal_return, truncate_return, uv_return, uv_truncate_return;
    uint32_t scale, zero, one;
    UnitRemainderRoutine remainder;
};

namespace packed_vertex_batch_detail {
inline bool BackedValue(const xbe::Image& image, uint32_t address, unsigned bytes,
                        uint64_t expected, bool read_only) {
    const auto* section = image.SectionAt(address);
    const auto offset = image.Offset(address);
    if (!section || offset < 0 || bytes > sizeof(expected) || (read_only && (section->flags & xbe::kWritable)) ||
        uint64_t(address) + bytes > uint64_t(section->va) + std::min(section->rsize, section->vsize) ||
        uint64_t(offset) + bytes > image.file.size())
        return false;
    for (unsigned i = 0; i < bytes; ++i)
        if (image.file[size_t(offset) + i] != uint8_t(expected >> (8 * i))) return false;
    return true;
}

inline bool BoundCall(const movie_wait_detail::Image& image, movie_wait_detail::Bytes bytes,
                      uint32_t entry, uint32_t instruction, uint32_t target) {
    return movie_wait_detail::Relative(bytes, entry, instruction + 1) == target &&
           image.CallAt(entry + instruction, target);
}

inline bool OwnedInstructions(const Analysis& analysis, std::span<const uint32_t> owner,
                              uint32_t start, uint32_t size) {
    auto instruction = std::lower_bound(owner.begin(), owner.end(), start);
    const uint32_t end = start + size;
    for (uint32_t at = start; at < end; ++instruction) {
        const auto* decoded = analysis.InsnAt(at);
        if (instruction == owner.end() || *instruction != at || !decoded || !decoded->len ||
            decoded->len > end - at || decoded->flow == Flow::Invalid)
            return false;
        at += decoded->len;
    }
    return true;
}
} // namespace packed_vertex_batch_detail

inline std::optional<PackedVertexBatchPlan> RecognizePackedVertexBatch(const Analysis& analysis,
                                                                      uint32_t owner) {
    namespace code = movie_wait_detail;
    using namespace packed_vertex_batch_detail;
    constexpr uint32_t selector_bytes = 103, begin_offset = 0x159, loop_bytes = 54;
    constexpr uint32_t stride_table = 30, leaf_slot = 97;
    constexpr uint32_t call_offset = 26, first_branch = 6, last_branch = 52, loop_head = 12;
    if (owner > std::numeric_limits<uint32_t>::max() - begin_offset - loop_bytes ||
        !analysis.functions.contains(owner) || analysis.cfg.native_local_x87 ||
        analysis.cfg.native_x87_arithmetic)
        return {};

    const code::Image image(analysis);
    const auto begin = owner + begin_offset;
    const auto resume = begin + loop_bytes;
    const auto loop = image.Code(begin, loop_bytes);
    const auto selector = image.Code(owner, selector_bytes);
    // Match the prologue, stride calculation, and 23-byte converter selection.
    // The two masked displacement operands are checked separately below.
    if (!code::Match(loop, loop_bytes, {}, 0x6471539d802daef4ull) ||
        !code::Match(selector, selector_bytes, {stride_table, leaf_slot}, 0x044b99ecd5a1ae2cull))
        return {};

    const uint32_t table = code::Word(selector, stride_table);
    // The 0x111A variant indexes the table at 10 and adds 20 to this byte.
    // The game can write the table, so the runtime still checks the live stride.
    if (table > std::numeric_limits<uint32_t>::max() - 10 ||
        !BackedValue(analysis.img, table + 10, 1, 24, false))
        return {};

    const auto body = analysis.Body(owner);
    const auto* call = analysis.InsnAt(begin + call_offset);
    const auto* skip = analysis.InsnAt(begin + first_branch);
    const auto* repeat = analysis.InsnAt(begin + last_branch);
    if (!image.CleanSpan(owner, selector_bytes, true) || !image.HasOnlyHeadEntry(owner, selector_bytes) ||
        !image.CleanSpan(begin, loop_bytes, false) || !image.HasOnlyHeadEntry(begin, loop_bytes) ||
        !OwnedInstructions(analysis, body, owner, selector_bytes) ||
        !OwnedInstructions(analysis, body, begin, loop_bytes) ||
        !std::binary_search(body.begin(), body.end(), resume) ||
        !call || call->flow != Flow::CallIndirect || call->len != 4 ||
        !skip || skip->flow != Flow::Jcc || skip->target != resume ||
        !repeat || repeat->flow != Flow::Jcc || repeat->target != begin + loop_head)
        return {};

    const uint32_t vertex = code::Word(selector, leaf_slot);
    constexpr auto vertex_bytes = PackedVertexBatchPlan::vertex_bytes;
    constexpr auto uv_bytes = PackedVertexBatchPlan::uv_bytes;
    const auto leaf = image.Code(vertex, vertex_bytes);
    // Copy positions and byte fields, convert two colors and three normals,
    // then convert the final two UV fields through the original CRT paths.
    if (!code::Match(leaf, vertex_bytes, {53,59,71,76,93,112,131,150}, 0xe92947483f50ee37ull) ||
        !image.Body(vertex, vertex_bytes) || !image.HasOnlyHeadEntry(vertex, vertex_bytes))
        return {};
    const uint32_t truncate = code::Relative(leaf, vertex, 59);
    const uint32_t normal = code::Relative(leaf, vertex, 93);
    const uint32_t uv = code::Relative(leaf, vertex, 150);
    const uint32_t scale = code::Word(leaf, 53);
    const auto quantize = RecognizeSignedVertexQuantization(analysis, normal);
    if (!quantize || quantize->callee != truncate ||
        scale != code::Word(leaf, 71) || !BackedValue(analysis.img, scale, 4, 0x437f0000u, true) ||
        !BoundCall(image, leaf, vertex, 58, truncate) || !BoundCall(image, leaf, vertex, 75, truncate) ||
        !BoundCall(image, leaf, vertex, 92, normal) || !BoundCall(image, leaf, vertex, 111, normal) ||
        !BoundCall(image, leaf, vertex, 130, normal) || !BoundCall(image, leaf, vertex, 149, uv))
        return {};

    const auto coords = image.Code(uv, uv_bytes);
    if (coords.size() != uv_bytes) return {};
    const auto zero = code::Word(coords, 9);
    const auto one = code::Word(coords, 57);
    if (!code::Match(coords, uv_bytes, {9,24,57,62,68,73}, 0xec5b72fee922f674ull) ||
        !image.Body(uv, uv_bytes) || !image.HasOnlyHeadEntry(uv, uv_bytes) ||
        scale != code::Word(coords, 68) ||
        !BackedValue(analysis.img, zero, 4, 0, true) ||
        !BackedValue(analysis.img, one, 8, 0x3ff0000000000000ull, true) ||
        !BoundCall(image, coords, uv, 23, truncate) || !BoundCall(image, coords, uv, 72, truncate))
        return {};
    const uint32_t remainder_entry = code::Relative(coords, uv, 62);
    const auto remainder = RecognizeUnitRemainder(analysis, remainder_entry);
    if (!BoundCall(image, coords, uv, 61, remainder_entry) || !remainder) return {};
    const auto return_from = [&](uint32_t address) { return address + analysis.InsnAt(address)->len; };
    return PackedVertexBatchPlan{begin, begin + call_offset, resume, vertex, uv,
        begin + loop_head, normal, truncate, remainder_entry, return_from(begin + call_offset),
        return_from(vertex + 130), quantize->continuation, return_from(vertex + 149),
        return_from(uv + 72), scale, zero, one, *remainder};
}

} // namespace temp_recomp

