#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace temp_recomp {

struct ControlWordGroup {
    static constexpr uint32_t tokens = 30;
    uint32_t control = 0;
    uint32_t reads = 0;
    uint32_t writes = 0;
    uint32_t length_shift = 0;
    uint32_t distance_mask = 0;
    uint32_t match_count = 0;
    uint32_t match_distance = 0;
    uint32_t match_high_byte = 0;

    bool FinalTokenIsMatch() const noexcept { return (control & 4u) != 0; }
};

namespace control_word_detail {

inline uint32_t ReadPair(const uint8_t* source) noexcept {
    return uint32_t(source[0]) | uint32_t(source[1]) << 8;
}

inline ControlWordGroup ReadGroup(const uint8_t* source) noexcept {
    const uint32_t control = ReadPair(source) | ReadPair(source + 2) << 16;
    const uint32_t shift = 14 - (control & 3);
    return {control, 4, 0, shift, (1u << shift) - 1};
}

inline std::optional<ControlWordGroup> ParseGroup(std::span<const uint8_t> source,
                                                  size_t history, size_t available) noexcept {
    if (source.size() < 4 + ControlWordGroup::tokens || available <= ControlWordGroup::tokens) return {};
    auto group = ReadGroup(source.data());
    // Each token consumes one byte, plus a second byte for each match.
    uint32_t matches = group.control & ~3u;
    group.reads += ControlWordGroup::tokens + std::popcount(matches);
    if (source.size() < group.reads) return {};

    uint32_t extra_output = 0;
    uint32_t preceding_matches = 0;
    while (matches) {
        const auto token = uint32_t(std::countl_zero(matches));
        const uint32_t pair = ReadPair(source.data() + 4 + token + preceding_matches);
        group.match_count = (pair >> group.length_shift) + 3;
        group.match_distance = (pair & group.distance_mask) + 1;
        group.match_high_byte = pair >> 8;
        if (group.match_distance > history && group.match_distance - history > token + extra_output) return {};
        extra_output += group.match_count - 1;
        ++preceding_matches;
        matches ^= 0x80000000u >> token;
    }
    group.writes = ControlWordGroup::tokens + extra_output;
    // The translated final group sets the original return values.
    if (group.writes >= available) return {};
    return group;
}

struct Cursor {
    const uint8_t* input;
    uint8_t* output;
};

inline Cursor WriteGroup(const ControlWordGroup& group, const uint8_t* source, uint8_t* out) noexcept {
    const auto* input = source + 4;
    uint32_t bits = group.control;
    for (unsigned token = 0; token < ControlWordGroup::tokens;) {
        const auto literals = std::min<unsigned>(std::countl_zero(bits), ControlWordGroup::tokens - token);
        if (literals) {
            std::memcpy(out, input, literals);
            out += literals;
            input += literals;
            bits <<= literals;
            token += literals;
            if (token == ControlWordGroup::tokens) break;
        }
        ++token;
        bits <<= 1;
        const auto pair = ReadPair(input);
        input += 2;
        const uint32_t count = (pair >> group.length_shift) + 3;
        const uint32_t distance = (pair & group.distance_mask) + 1;
        const auto* history = out - distance;
        if (distance >= count) std::memcpy(out, history, count);
        else if (distance == 1) std::memset(out, *history, count);
        else for (unsigned i = 0; i < count; ++i) out[i] = history[i];
        out += count;
    }
    return {input, out};
}

} // namespace control_word_detail

struct ResidentControlWordRun {
    size_t reads = 0, writes = 0, groups = 0;
    ControlWordGroup last;
    uint32_t last_match_count = 0, last_match_distance = 0;
};

template<bool Write>
inline ResidentControlWordRun ScanResidentControlGroups(std::span<const uint8_t> source,
                                                        size_t output_bytes, size_t produced,
                                                        uint8_t* output) noexcept {
    using namespace control_word_detail;
    ResidentControlWordRun result;
    if (produced > output_bytes) return result;
    for (;;) {
        const auto group = ParseGroup(source.subspan(result.reads), produced + result.writes,
                                      output_bytes - produced - result.writes);
        if (!group) return result;
        if constexpr (Write)
            WriteGroup(*group, source.data() + result.reads, output + produced + result.writes);
        result.last = *group;
        result.reads += group->reads;
        result.writes += group->writes;
        ++result.groups;
        if (group->match_distance) {
            result.last_match_count = group->match_count;
            result.last_match_distance = group->match_distance;
        }
    }
}

// Input and output are disjoint and stable for this call. Limited input
// leaves the original refill and final group in control.
inline ResidentControlWordRun DecodeResidentControlGroups(std::span<const uint8_t> source,
                                                          std::span<uint8_t> output,
                                                          size_t produced) noexcept {
    return ScanResidentControlGroups<true>(source, output.size(), produced, output.data());
}

inline ResidentControlWordRun PlanResidentControlGroups(std::span<const uint8_t> source,
                                                        size_t output_bytes, size_t produced) noexcept {
    return ScanResidentControlGroups<false>(source, output_bytes, produced, nullptr);
}

// Use only the input accepted by the plan while the same capture is held.
inline void WritePlannedControlGroups(const uint8_t* source, uint8_t* output,
                                     size_t groups) noexcept {
    using namespace control_word_detail;
    Cursor cursor{source, output};
    for (size_t i = 0; i < groups; ++i)
        cursor = WriteGroup(ReadGroup(cursor.input), cursor.input, cursor.output);
}

} // namespace temp_recomp
