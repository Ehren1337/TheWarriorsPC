#pragma once

#include "xbe_image_bytes.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <span>
#include <vector>

namespace temp_recomp {

class RetainedImage {
    static constexpr size_t kBlock = 64;
    static constexpr size_t kProbeLimit = 128;
    static constexpr size_t kGroupSlots = 32;
    static constexpr uint32_t kLiteralGroup = uint32_t(1) << 31;

    size_t total_ = 0, first_ = 0, end_ = 0;
    // Stored bytes are the raw prefix, the block dictionary, and the raw suffix.
    XbeImageBytes direct_;
    // Moving the byte owner preserves its allocation and both views.
    const uint8_t* dictionary_ = nullptr;
    const uint8_t* suffix_ = nullptr;
    std::vector<uint16_t> slots_;
    // A group stores the first dictionary slot of a consecutive sequence, or
    // a tagged offset into the literal slots. An empty group table uses the
    // original flat index.
    std::vector<uint32_t> groups_;

    static bool ConsecutiveSlots(std::span<const uint16_t> slots) noexcept {
        const uint32_t first = slots.front();
        if (slots.back() != first + slots.size() - 1) return false;

        // The end check bounds every lane of the in-range four-slot words.
        constexpr auto increment = std::bit_cast<uint64_t>(std::array<uint16_t, 4>{4, 4, 4, 4});
        auto expected = std::bit_cast<uint64_t>(std::array<uint16_t, 4>{
            static_cast<uint16_t>(first), static_cast<uint16_t>(first + 1),
            static_cast<uint16_t>(first + 2), static_cast<uint16_t>(first + 3)});
        size_t i = 0;
        for (; i + 4 <= slots.size(); i += 4, expected += increment) {
            uint64_t word;
            std::memcpy(&word, slots.data() + i, sizeof(word));
            if (word != expected) return false;
        }
        for (; i < slots.size(); ++i)
            if (slots[i] != first + i) return false;
        return true;
    }

    void CompactSlots() {
        if (slots_.size() > kLiteralGroup) return;
        const auto count = (slots_.size() + kGroupSlots - 1) / kGroupSlots;

        std::vector<uint32_t> groups(count);
        size_t literals = 0;
        for (size_t group = 0, start = 0; group < count; ++group, start += kGroupSlots) {
            const size_t length = std::min(slots_.size() - start, kGroupSlots);
            if (ConsecutiveSlots(std::span(slots_).subspan(start, length))) {
                groups[group] = slots_[start];
            } else {
                groups[group] = kLiteralGroup | static_cast<uint32_t>(literals);
                literals += length;
            }
        }
        if (groups.capacity() * sizeof(uint32_t) + literals * sizeof(uint16_t) >=
            slots_.capacity() * sizeof(uint16_t)) return;

        std::vector<uint16_t> literal_slots(literals);
        if (groups.capacity() * sizeof(uint32_t) + literal_slots.capacity() * sizeof(uint16_t) >=
            slots_.capacity() * sizeof(uint16_t)) return;
        for (size_t group = 0, start = 0; group < count; ++group, start += kGroupSlots) {
            if (!(groups[group] & kLiteralGroup)) continue;
            const size_t length = std::min(slots_.size() - start, kGroupSlots);
            std::copy_n(slots_.data() + start, length, literal_slots.data() + (groups[group] & ~kLiteralGroup));
        }
        slots_ = std::move(literal_slots);
        groups_ = std::move(groups);
    }

    template<bool Grouped>
    uint32_t Slot(size_t block) const noexcept {
        if constexpr (!Grouped) return slots_[block];
        const auto group = groups_[block / kGroupSlots];
        const auto index = (group & ~kLiteralGroup) + block % kGroupSlots;
        return group & kLiteralGroup ? slots_[index] : static_cast<uint32_t>(index);
    }

    void CopyGroupedBlocks(size_t block, size_t count, uint8_t* out) const noexcept {
        const auto* dictionary = dictionary_;
        while (count) {
            const uint32_t group = groups_[block / kGroupSlots];
            const size_t within = block % kGroupSlots;
            size_t length = std::min(count, kGroupSlots - within);
            const auto index = (group & ~kLiteralGroup) + within;
            if (group & kLiteralGroup) {
                for (size_t i = 0; i < length; ++i)
                    std::memcpy(out + i * kBlock, dictionary + slots_[index + i] * kBlock, kBlock);
            } else {
                while (length < count && groups_[(block + length) / kGroupSlots] == index + length)
                    length += std::min(count - length, kGroupSlots);
                std::memcpy(out, dictionary + index * kBlock, length * kBlock);
            }
            block += length;
            count -= length;
            out += length * kBlock;
        }
    }

    static uint64_t Hash(const uint8_t* data) noexcept {
        uint64_t low = 0, high = 0;
        for (size_t at = 0; at < kBlock; at += 16) {
            uint64_t a, b;
            std::memcpy(&a, data + at, sizeof(a));
            std::memcpy(&b, data + at + 8, sizeof(b));
            low = std::rotl(low, 13) + a;
            high = std::rotl(high, 17) + b;
        }
        uint64_t value = (low ^ std::rotl(high, 23)) * 0x9e6c63d0676a9a99ULL;
        return value ^ (value >> 32);
    }

    static bool GrowDictionary(std::vector<uint16_t>& dictionary,
                               std::span<const uint8_t* const> representatives, size_t maximum) {
        // Rehashing changes positions only. The original index remains stable.
        for (size_t buckets = dictionary.size() * 2; buckets <= maximum; buckets *= 2) {
            std::vector<uint16_t> next(buckets);
            const auto mask = buckets - 1;
            bool complete = true;
            for (size_t i = 0; i < representatives.size(); ++i) {
                size_t bucket = Hash(representatives[i]) & mask;
                size_t probe = 0;
                while (probe < kProbeLimit && next[bucket]) {
                    ++probe;
                    bucket = (bucket + 1) & mask;
                }
                if (probe == kProbeLimit) {
                    complete = false;
                    break;
                }
                next[bucket] = static_cast<uint16_t>(i + 1);
            }
            if (complete) {
                dictionary.swap(next);
                return true;
            }
        }
        return false;
    }

    static std::optional<RetainedImage> Pack(std::span<const uint8_t> data, size_t first, size_t bytes,
                                             XbeImageBytes* owner) {
        constexpr size_t minimum_saving = 1 << 20;
        constexpr size_t max_blocks = 65535;
        if (first > data.size() || bytes > data.size() - first || bytes < 2 * minimum_saving)
            return {};
        const size_t sections = bytes / kBlock;
        RetainedImage result;
        result.total_ = data.size();
        result.first_ = first;
        result.end_ = first + sections * kBlock;
        const auto maximum_buckets = std::bit_ceil(std::min(sections, max_blocks) * 2);
        const auto reserved_blocks = std::min(sections / 8, max_blocks);
        std::vector<uint16_t> dictionary(std::bit_ceil(reserved_blocks * 2));
        std::vector<const uint8_t*> representatives;
        representatives.reserve(reserved_blocks);
        const auto* source = data.data() + first;
        result.slots_.reserve(sections);
        constexpr size_t blocks_per_comparison = 32;
        constexpr size_t retry_distance = 4 * blocks_per_comparison;
        size_t next_probe = 0;
        for (size_t i = 0; i < sections; ++i) {
            const auto* block = source + i * kBlock;
            const auto hash = Hash(block);
            uint16_t index = 0;
            do {
                const auto mask = dictionary.size() - 1;
                size_t bucket = hash & mask;
                for (size_t probe = 0; probe < kProbeLimit; ++probe) {
                    index = dictionary[bucket];
                    if (!index) {
                        if (representatives.size() == max_blocks) return {};
                        if (representatives.size() == dictionary.size() / 2) break;
                        representatives.push_back(block);
                        index = dictionary[bucket] = static_cast<uint16_t>(representatives.size());
                        break;
                    }
                    if (std::memcmp(representatives[index - 1], block, kBlock) == 0)
                        break;
                    index = 0;
                    bucket = (bucket + 1) & mask;
                }
                if (!index && !GrowDictionary(dictionary, representatives, maximum_buckets)) return {};
            } while (!index);
            result.slots_.push_back(index - 1);
            if (i < next_probe) continue;
            const auto* exact_match = representatives[index - 1];
            if (exact_match == block) continue;

            // Earlier blocks already have stable dictionary slots. Verify the
            // original bytes before reusing those slots, and stop at the
            // current input so the source slots are always initialized.
            const auto previous = size_t(exact_match - source) / kBlock;
            const auto limit = std::min(sections - i, i - previous);
            size_t matched = 1;
            while (matched < limit) {
                const auto count = std::min(limit - matched, blocks_per_comparison);
                const auto offset = matched * kBlock;
                if (std::memcmp(exact_match + offset, block + offset, count * kBlock) != 0)
                    break;
                matched += count;
            }
            if (matched == 1) {
                // Give isolated duplicates a bounded return to ordinary hashing.
                next_probe = i + retry_distance;
                continue;
            }
            result.slots_.resize(i + matched);
            std::copy_n(result.slots_.data() + previous + 1, matched - 1,
                        result.slots_.data() + i + 1);
            i += matched - 1;
        }
        const auto dictionary_bytes = representatives.size() * kBlock;
        const auto retained_bytes = data.size() - (result.end_ - first) + dictionary_bytes;
        if (retained_bytes + result.AllocatedBytes() > data.size() - minimum_saving) return {};

        // Decide whether to keep the packed image before modifying its owner.
        std::vector<uint16_t>().swap(dictionary);
        try {
            result.CompactSlots();
        } catch (const std::bad_alloc&) {
            // The original slot table is intact if the optional compaction fails.
        }
        if (retained_bytes + result.AllocatedBytes() > data.size() - minimum_saving) return {};
        const auto stored_suffix = first + dictionary_bytes;
        if (owner && owner->CanReuseForPacking()) {
            // First occurrences are discovered in source order. Each moves
            // by whole blocks toward the front, behind every unread block.
            uint8_t* destination = owner->data() + first;
            for (const auto* block : representatives) {
                if (destination != block) std::memcpy(destination, block, kBlock);
                destination += kBlock;
            }
            owner->RemovePackedRange(stored_suffix, result.end_);
            result.direct_ = std::move(*owner);
        } else {
            std::vector<uint8_t> direct;
            direct.reserve(retained_bytes);
            direct.insert(direct.end(), data.begin(), data.begin() + first);
            for (const auto* block : representatives)
                direct.insert(direct.end(), block, block + kBlock);
            direct.insert(direct.end(), data.begin() + result.end_, data.end());
            result.direct_ = XbeImageBytes(std::move(direct));
        }
        result.dictionary_ = result.direct_.data() + first;
        result.suffix_ = result.direct_.data() + stored_suffix;
        return result;
    }

public:
    static std::optional<RetainedImage> Pack(std::span<const uint8_t> data, size_t first, size_t bytes) {
        return Pack(data, first, bytes, nullptr);
    }

    static std::optional<RetainedImage> Pack(XbeImageBytes& data, size_t first, size_t bytes) {
        return Pack(data.View(), first, bytes, &data);
    }

    size_t Size() const noexcept { return total_; }
    size_t AllocatedBytes() const noexcept {
        return direct_.capacity() + slots_.capacity() * sizeof(uint16_t) +
            groups_.capacity() * sizeof(uint32_t);
    }

    std::span<const uint8_t> Direct(size_t offset, size_t count) const noexcept {
        if (!count || offset > total_ || count > total_ - offset) return {};
        if (offset <= first_ && count <= first_ - offset)
            return {direct_.data() + offset, count};
        if (offset >= end_)
            return {suffix_ + (offset - end_), count};
        return {};
    }

    // Keep fixed-size scalar reads inline when the caller knows the size.
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((always_inline))
#endif
    bool Copy(size_t offset, std::span<uint8_t> out) const noexcept {
        if (offset > total_ || out.size() > total_ - offset) return false;
        if (out.empty()) return true;
        // The bounds above already cover both direct spans.
        if (offset < first_ && out.size() <= first_ - offset) {
            std::memcpy(out.data(), direct_.data() + offset, out.size());
            return true;
        }
        if (offset >= end_) {
            std::memcpy(out.data(), suffix_ + (offset - end_), out.size());
            return true;
        }
        // A small read within one stored block needs no boundary handling.
        const auto position = offset - first_;
        const auto within = position % kBlock;
        if (position < end_ - first_ && out.size() <= kBlock - within) {
            const auto block = position / kBlock;
            const auto slot = groups_.empty() ? Slot<false>(block) : Slot<true>(block);
            std::memcpy(out.data(), dictionary_ + slot * kBlock + within, out.size());
            return true;
        }
        if (groups_.empty()) return CopyPacked<false>(offset, out);
        return CopyPacked<true>(offset, out);
    }

private:
    template<bool Grouped>
    bool CopyPacked(size_t offset, std::span<uint8_t> out) const noexcept {
        const auto* dictionary = dictionary_;
        if constexpr (Grouped) {
            // Direct copies were checked by the caller. A read contained in
            // one consecutive group needs a single offset and one copy.
            if (offset >= first_) {
                constexpr size_t group_bytes = kGroupSlots * kBlock;
                const auto position = offset - first_;
                const auto within = position % group_bytes;
                if (out.size() <= group_bytes - within && out.size() <= end_ - offset) {
                    const uint32_t group = groups_[position / group_bytes];
                    if (!(group & kLiteralGroup)) {
                        const auto* bytes = dictionary + group * kBlock;
                        std::memcpy(out.data(), bytes + within, out.size());
                        return true;
                    }
                }
            }
        }
        if (offset < first_) {
            const auto count = first_ - offset;
            std::memcpy(out.data(), direct_.data() + offset, count);
            out = out.subspan(count);
            offset = first_;
        }
        const size_t packed_bytes = std::min(out.size(), end_ - offset);
        size_t block = (offset - first_) / kBlock;
        const auto leading_offset = (offset - first_) % kBlock;
        size_t copied = 0;
        if (leading_offset) {
            copied = std::min(packed_bytes, kBlock - leading_offset);
            std::memcpy(out.data(), dictionary + Slot<Grouped>(block++) * kBlock + leading_offset, copied);
        }
        if constexpr (!Grouped) {
            for (; packed_bytes - copied >= kBlock; copied += kBlock)
                std::memcpy(out.data() + copied, dictionary + slots_[block++] * kBlock, kBlock);
        } else {
            const auto whole_blocks = (packed_bytes - copied) / kBlock;
            CopyGroupedBlocks(block, whole_blocks, out.data() + copied);
            block += whole_blocks;
            copied += whole_blocks * kBlock;
        }
        if (copied < packed_bytes)
            std::memcpy(out.data() + copied, dictionary + Slot<Grouped>(block) * kBlock, packed_bytes - copied);
        if (packed_bytes < out.size())
            std::memcpy(out.data() + packed_bytes, suffix_, out.size() - packed_bytes);
        return true;
    }
};

} // namespace temp_recomp
