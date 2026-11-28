#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>

namespace temp_recomp {

inline uint32_t InflateRead32(const uint8_t* bytes) noexcept {
    uint32_t value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

// Both starts must be in the same coordinate system. A clipped table
// exposes only complete entries before the first writable output byte.
constexpr uint32_t InflateTablePrefix(uint32_t table, uint32_t bytes, uint32_t output) noexcept {
    return table < output ? std::min(bytes, output - table) & ~7u : 0;
}

struct InflateTokenResult {
    uint32_t hold, bits, input, output;
    uint32_t last_entry = 0;
    uint32_t last_length = 0;
    uint32_t distance_subtable_width = 0;
    uint32_t source_end = 0;
    uint8_t last_byte = 0;
    enum class Copy { Literal, Linear, Wrapped, Split } last_copy = Copy::Literal;
    bool used_distance_subtable = false;
    bool last_match_wrapped = false;
};

struct InflateDecodeBuffers {
    std::span<const uint8_t> input;
    std::span<uint8_t> window;
    std::span<const uint8_t> literal_table, distance_table;
    std::span<const uint32_t, 16> masks;
    uint32_t literal_mask, distance_mask;
    uint32_t available_output;
};

namespace inflate_tokens_detail {

struct Bits {
    std::span<const uint8_t> bytes;
    uint32_t hold, count, offset;

    bool Refill(uint32_t target) noexcept {
        while (count < target) {
            if (offset == bytes.size()) return false;
            hold |= uint32_t(bytes[offset++]) << count;
            count += 8;
        }
        return true;
    }

    bool Drop(uint32_t width) noexcept {
        // Unsigned subtraction also rejects a zero-width entry.
        if (width - 1 >= std::min(count, 15u)) return false;
        hold >>= width;
        count -= width;
        return true;
    }
};

struct Entry {
    uint32_t index, operation, value;
    uint32_t subtable_width = 0;
    bool used_subtable = false;
};

inline bool Decode(std::span<const uint8_t> table, const InflateDecodeBuffers& buffers,
                   Bits& bits, uint32_t root_mask, bool literal, Entry& result) noexcept {
    uint32_t index = bits.hold & root_mask;
    for (;;) {
        if (index >= table.size() / 8) return false;
        const auto* entry = table.data() + index * 8;
        const uint32_t op = entry[0];
        if (!bits.Drop(entry[1])) return false;
        if (result.used_subtable) result.subtable_width = entry[1];
        if ((literal && op == 0) || (op & 16)) {
            result.index = index;
            result.operation = op;
            result.value = InflateRead32(entry + 4);
            return true;
        }
        if (op == 0 || op >= buffers.masks.size() || bits.count < op) return false;
        const uint64_t next = uint64_t(index) + InflateRead32(entry + 4) + (bits.hold & buffers.masks[op]);
        if (next >= table.size() / 8) return false;
        index = static_cast<uint32_t>(next);
        result.used_subtable = true;
    }
}

// Caller proves the source and destination spans do not overlap. Short
// lengths use fixed-size head and tail copies entirely within those spans.
inline void CopyMatch(uint8_t* output, const uint8_t* source, uint32_t length) noexcept {
    if (length == 3) {
        std::memcpy(output, source, 2);
        output[2] = source[2];
        return;
    }
    if (length <= 16) {
        if (length >= 8) {
            std::memcpy(output, source, 8);
            std::memcpy(output + length - 8, source + length - 8, 8);
        } else if (length >= 4) {
            std::memcpy(output, source, 4);
            std::memcpy(output + length - 4, source + length - 4, 4);
        } else if (length >= 2) {
            std::memcpy(output, source, 2);
            std::memcpy(output + length - 2, source + length - 2, 2);
        } else {
            *output = *source;
        }
    } else {
        std::memcpy(output, source, length);
    }
}
inline void Repeat(uint8_t* output, uint32_t distance, uint32_t length) noexcept {
    if (length <= distance) {
        CopyMatch(output, output - distance, length);
        return;
    }
    if (distance == 1) {
        std::memset(output, output[-1], length);
        return;
    }
    uint32_t done = distance;
    std::memcpy(output, output - distance, done);
    while (done < length) {
        const uint32_t count = std::min(done, length - done);
        std::memcpy(output + done, output, count);
        done += count;
    }
}

} // namespace inflate_tokens_detail

// Consume complete literals and matches in an old Inflate fast loop. Bytes,
// tables, and masks are stable throughout the call. Keep the reference decoder
// responsible for terminal tokens and any unproved token shape.
template<bool TrackLastMatchWrap>
inline InflateTokenResult ConsumeInflateTokensImpl(
    const InflateDecodeBuffers& buffers, uint32_t hold, uint32_t bits, uint32_t start) noexcept {
    using namespace inflate_tokens_detail;
    InflateTokenResult result{hold, bits, 0, start};
    if (bits > 27 || start > buffers.window.size() ||
        buffers.available_output > buffers.window.size() - start)
        return result;

    const uint32_t output_end = start + buffers.available_output;
    uint8_t* const window = buffers.window.data();
    const uint32_t window_size = static_cast<uint32_t>(buffers.window.size());
    while (output_end - result.output >= 258 && buffers.input.size() - result.input >= 10) {
        Bits queue{buffers.input, result.hold, result.bits, result.input};
        Entry literal{}, distance{};
        if (!queue.Refill(20) || !Decode(buffers.literal_table, buffers, queue, buffers.literal_mask, true, literal))
            break;

        if (literal.operation == 0) {
            window[result.output++] = static_cast<uint8_t>(literal.value);
            result.last_entry = literal.index;
            result.last_copy = InflateTokenResult::Copy::Literal;
        } else {
            const uint32_t length_extra = literal.operation & 15;
            if (queue.count < length_extra || literal.value > 258) break;
            const uint32_t length = literal.value + (queue.hold & buffers.masks[length_extra]);
            if (length < 3 || length > 258) break;
            queue.hold >>= length_extra;
            queue.count -= length_extra;
            if (!queue.Refill(15) ||
                !Decode(buffers.distance_table, buffers, queue, buffers.distance_mask, false, distance))
                break;

            const uint32_t distance_extra = distance.operation & 15;
            if (distance.value > window_size || !queue.Refill(distance_extra)) break;
            const uint32_t back = distance.value + (queue.hold & buffers.masks[distance_extra]);
            if (back == 0 || back > window_size) break;
            queue.hold >>= distance_extra;
            queue.count -= distance_extra;

            const uint32_t position = result.output;
            if constexpr (TrackLastMatchWrap) result.last_match_wrapped = back > position;
            if (back <= position) {
                Repeat(window + position, back, length);
                result.last_copy = InflateTokenResult::Copy::Linear;
                result.source_end = position - back + length;
            } else {
                const uint32_t past_end = back - position;
                const uint32_t start_copy = window_size - past_end;
                const uint32_t first = std::min(length, past_end);
                std::memmove(window + position, window + start_copy, first);
                result.last_copy = InflateTokenResult::Copy::Wrapped;
                result.source_end = start_copy + first;
                if (first != length) {
                    Repeat(window + position + first, back, length - first);
                    result.last_copy = InflateTokenResult::Copy::Split;
                    result.source_end = length - first;
                }
            }
            result.output += length;
            result.last_byte = window[result.output - 1];
            result.last_length = length;
            if (distance.used_subtable) {
                result.used_distance_subtable = true;
                result.distance_subtable_width = distance.subtable_width;
            }
        }
        result.input = queue.offset;
        result.hold = queue.hold;
        result.bits = queue.count;
    }
    return result;
}

inline InflateTokenResult ConsumeInflateTokens(
    const InflateDecodeBuffers& buffers, uint32_t hold, uint32_t bits, uint32_t start) noexcept {
    return ConsumeInflateTokensImpl<false>(buffers, hold, bits, start);
}

} // namespace temp_recomp
