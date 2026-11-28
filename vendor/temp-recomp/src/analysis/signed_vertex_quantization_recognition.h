#pragma once

#include "movie_wait_recognition.h"

#include <array>

namespace temp_recomp {

struct SignedVertexQuantizationRoutine {
    static constexpr uint32_t bytes = 84;
    static constexpr uint32_t callee_bytes = 117;
    uint32_t callee;
    uint32_t continuation;
};

inline std::optional<SignedVertexQuantizationRoutine> RecognizeSignedVertexQuantization(
    const Analysis& analysis, uint32_t entry) {
    using Routine = SignedVertexQuantizationRoutine;
    namespace decoded = movie_wait_detail;
    constexpr uint32_t call = 27;
    const decoded::Image image(analysis);
    const auto code = image.Code(entry, Routine::bytes);
    if (!decoded::Match(code, Routine::bytes, {call + 1}, 0x39c0e15780a7b41cull))
        return {};
    const uint32_t callee = decoded::Relative(code, entry, call + 1);
    if (!decoded::Match(image.Code(callee, Routine::callee_bytes), Routine::callee_bytes, {},
                        0x401dfa8ffc792418ull) ||
        !image.CallAt(entry + call, callee) || !image.Body(entry, Routine::bytes) ||
        !image.Body(callee, Routine::callee_bytes) || !image.HasOnlyHeadEntry(entry, Routine::bytes))
        return {};
    return Routine{callee, entry + call + 5};
}

struct SignedVertexQuantizationRun {
    static constexpr uint32_t second = 19, third = 38, bytes = 43;
    uint32_t start;
    uint32_t target;
};

namespace signed_vertex_detail {

struct QuantizationGap {
    uint8_t accumulator;
    uint32_t second_instruction;
};

// Match a load, accumulator update, push, width selection and shift. The
// load may be scheduled before or after the accumulator update.
constexpr std::optional<QuantizationGap> RecognizeGap(std::span<const uint8_t, 14> code,
                                                     uint8_t update_opcode) {
    const bool load_first = code[0] == 0x8b && (code[1] & 0xc0) == 0x40;
    const auto* load = code.data() + (load_first ? 0 : 2);
    const auto* update = code.data() + (load_first ? 3 : 0);
    if (load[0] != 0x8b || (load[1] & 0xc0) != 0x40 || (load[1] & 7) == 4 ||
        update[0] != update_opcode || (update[1] & 0xc7) != 0xc0)
        return {};

    const uint8_t source = (load[1] >> 3) & 7;
    const uint8_t accumulator = (update[1] >> 3) & 7;
    // The original quantizer overwrites EAX, ECX and EDX. ESP must stay
    // under the original pushes and returns throughout the run.
    if (accumulator < 3 || accumulator == 4 || source == 4 || source == accumulator ||
        (load_first && source == 0) || code[5] != 0x50 + source)
        return {};
    constexpr std::array<uint8_t, 5> width{0xb8, 0x0b, 0, 0, 0};
    if (!std::equal(width.begin(), width.end(), code.begin() + 6) || code[11] != 0xc1 ||
        code[12] != 0xe0 + accumulator || code[13] != 0x0b)
        return {};
    return QuantizationGap{accumulator, load_first ? 3u : 2u};
}

} // namespace signed_vertex_detail

inline std::optional<SignedVertexQuantizationRun> RecognizeSignedVertexQuantizationRun(
    const Analysis& analysis, std::span<const uint32_t> body, uint32_t target) {
    using Run = SignedVertexQuantizationRun;
    if (body.size() < 13) return {};
    const uint32_t start = body.front();
    const movie_wait_detail::Image image(analysis);
    const auto code = image.Code(start, Run::bytes);
    if (code.empty()) return {};
    const auto first_gap = signed_vertex_detail::RecognizeGap(code.subspan<5, 14>(), 0x8b);
    const auto second_gap = signed_vertex_detail::RecognizeGap(code.subspan<Run::second + 5, 14>(), 0x0b);
    if (!first_gap || !second_gap || first_gap->accumulator != second_gap->accumulator ||
        !image.CallAt(start, target) || !image.CallAt(start + Run::second, target) ||
        !image.CallAt(start + Run::third, target) || !image.Instructions(start, Run::bytes, false) ||
        !image.HasOnlyHeadEntry(start, Run::bytes)) return {};
    const std::array<uint32_t, 13> instructions{0, 5, 5 + first_gap->second_instruction, 10, 11, 16,
        19, 24, 24 + second_gap->second_instruction, 29, 30, 35, 38};
    if (!std::equal(instructions.begin(), instructions.end(), body.begin(),
        [start](uint32_t offset, uint32_t address) { return start + offset == address; })) return {};
    return Run{start, target};
}

struct SignedVertexColorCalls {
    uint32_t first;
    uint32_t second;
};

// Two byte conversions immediately preceding an already verified quantizer
// run. Keep both float loads, multiplies, and byte stores in guest order.
inline std::optional<SignedVertexColorCalls> RecognizeSignedVertexColorCalls(
    const Analysis& analysis, const SignedVertexQuantizationRun& run, uint32_t callee) {
    namespace decoded = movie_wait_detail;
    constexpr uint32_t prefix_size = 44;
    constexpr uint32_t first = 10, second = 27;
    if (run.start < prefix_size) return {};
    const uint32_t start = run.start - prefix_size;
    const decoded::Image image(analysis);
    const auto code = image.Code(start, prefix_size);
    if (!decoded::Match(code, prefix_size, {5, first + 1, 23, second + 1}, 0x1ca1a079590e4417ull) ||
        decoded::Word(code, 5) != decoded::Word(code, 23) ||
        !image.CallAt(start + first, callee) || !image.CallAt(start + second, callee) ||
        !image.Instructions(start, prefix_size, false) ||
        !image.HasOnlyHeadEntry(start, prefix_size + SignedVertexQuantizationRun::bytes)) return {};
    return SignedVertexColorCalls{start + first, start + second};
}

} // namespace temp_recomp
