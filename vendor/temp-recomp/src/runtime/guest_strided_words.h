#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

namespace temp_recomp {

// A dense array of records containing rows with the same selection of 4-byte
// fields. Queries check byte overlap, including unaligned or straddling accesses.
// This describes guest virtual addresses in one already resolved backing. The
// caller is responsible for aliases, synchronization, and observing all reads
// and writes relevant to a deferred producer. A matching range alone grants no
// permission to defer guest-visible stores.
class GuestStridedWords {
public:
    static std::optional<GuestStridedWords> Make(uint32_t begin, uint32_t record_stride,
                                                uint32_t records, uint32_t row_stride,
                                                uint32_t rows, uint64_t fields) noexcept {
        if (begin % 4 || !records || !rows || !row_stride || row_stride > 256 ||
            row_stride % 4 || record_stride % 4 || !fields) {
            return std::nullopt;
        }
        const unsigned width = row_stride / 4;
        if (width < 64 && fields >> width) return std::nullopt;
        // Derive the end without doing a potentially overflowing product or sum.
        const uint64_t row_extent = uint64_t(row_stride) * rows;
        if (row_extent > record_stride) return std::nullopt;
        const uint64_t last_record = uint64_t(records - 1) * record_stride;
        const uint64_t remaining = kGuestLimit - begin;
        if (last_record > remaining || row_extent > remaining - last_record) return std::nullopt;
        return GuestStridedWords(begin, uint64_t(begin) + last_record + row_extent,
                                 record_stride, row_stride, uint32_t(row_extent), fields);
    }

    // Malformed or wrapping guest accesses are conservatively treated as a
    // conflict so the caller can retain the original access/fault behavior.
    bool Intersects(uint32_t address, uint64_t bytes) const noexcept {
        if (!bytes) return false;
        if (bytes > kGuestLimit - address) return true;
        const uint64_t access_end = uint64_t(address) + bytes;
        if (address >= end_ || access_end <= begin_) return false;

        const uint64_t first = std::max<uint64_t>(begin_, address) - begin_;
        const uint64_t last = std::min(end_, access_end) - begin_ - 1;
        const auto record_first = first / record_stride_;
        const auto record_last = last / record_stride_;
        const auto in_first = static_cast<uint32_t>(first % record_stride_);
        const auto in_last = static_cast<uint32_t>(last % record_stride_);
        if (record_first == record_last) return InRecord(in_first, in_last);
        if (record_last - record_first > 1) return true;
        return InRecord(in_first, record_stride_ - 1) || InRecord(0, in_last);
    }

private:
    static constexpr uint64_t kGuestLimit = uint64_t(1) << 32;

    GuestStridedWords(uint32_t begin, uint64_t end, uint32_t record_stride, uint32_t row_stride,
                      uint32_t row_extent, uint64_t fields) noexcept
        : begin_(begin), end_(end), record_stride_(record_stride), row_stride_(row_stride),
          row_extent_(row_extent), fields_(fields) {}

    bool InRecord(uint32_t first, uint32_t last) const noexcept {
        if (first >= row_extent_) return false;
        last = std::min(last, row_extent_ - 1);
        const auto row_first = first / row_stride_;
        const auto row_last = last / row_stride_;
        const auto word_first = (first % row_stride_) / 4;
        const auto word_last = (last % row_stride_) / 4;
        const auto suffix = ~uint64_t(0) << word_first;
        const auto prefix = ~uint64_t(0) >> (63 - word_last);
        if (row_first == row_last) return (fields_ & suffix & prefix) != 0;
        return row_last - row_first > 1 || (fields_ & (suffix | prefix)) != 0;
    }

    uint32_t begin_;
    uint64_t end_;
    uint32_t record_stride_, row_stride_, row_extent_;
    uint64_t fields_;
};

} // namespace temp_recomp
