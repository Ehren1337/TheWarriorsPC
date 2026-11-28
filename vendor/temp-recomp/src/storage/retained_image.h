#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace temp_recomp {

class RetainedImage {
    static constexpr size_t kBlock = 64;
    using Block = std::array<uint8_t, kBlock>;
    static constexpr size_t kProbeLimit = 128;

    size_t total_ = 0, first_ = 0, end_ = 0;
    std::vector<uint8_t> direct_;
    std::vector<Block> blocks_;
    std::vector<uint16_t> slots_;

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

public:
    static std::optional<RetainedImage> Pack(std::span<const uint8_t> data, size_t first, size_t bytes) {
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
        }
        const auto direct_bytes = data.size() - (result.end_ - first);
        if (direct_bytes + representatives.size() * sizeof(Block) + result.AllocatedBytes() >
            data.size() - minimum_saving) return {};

        // The original image stays alive throughout the search. Only the
        // final dictionary copies bytes and reserves exactly its entry count.
        std::vector<uint16_t>().swap(dictionary);
        result.blocks_.reserve(representatives.size());
        for (const auto* block : representatives)
            std::memcpy(result.blocks_.emplace_back().data(), block, kBlock);
        std::vector<const uint8_t*>().swap(representatives);
        if (direct_bytes + result.AllocatedBytes() > data.size() - minimum_saving)
            return {};
        result.direct_.reserve(direct_bytes);
        result.direct_.insert(result.direct_.end(), data.begin(), data.begin() + first);
        result.direct_.insert(result.direct_.end(), data.begin() + result.end_, data.end());
        return result;
    }

    size_t Size() const noexcept { return total_; }
    size_t AllocatedBytes() const noexcept {
        return direct_.capacity() + blocks_.capacity() * sizeof(Block) + slots_.capacity() * sizeof(uint16_t);
    }

    std::span<const uint8_t> Direct(size_t offset, size_t count) const noexcept {
        if (!count || offset > total_ || count > total_ - offset) return {};
        if (offset <= first_ && count <= first_ - offset)
            return {direct_.data() + offset, count};
        if (offset >= end_)
            return {direct_.data() + offset - (end_ - first_), count};
        return {};
    }

    bool Copy(size_t offset, std::span<uint8_t> out) const noexcept {
        if (offset > total_ || out.size() > total_ - offset) return false;
        if (out.empty()) return true;
        if (const auto direct = Direct(offset, out.size()); !direct.empty()) {
            std::memcpy(out.data(), direct.data(), out.size());
            return true;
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
            std::memcpy(out.data(), blocks_[slots_[block++]].data() + leading_offset, copied);
        }
        for (; packed_bytes - copied >= kBlock; copied += kBlock)
            std::memcpy(out.data() + copied, blocks_[slots_[block++]].data(), kBlock);
        if (copied < packed_bytes)
            std::memcpy(out.data() + copied, blocks_[slots_[block]].data(), packed_bytes - copied);
        if (packed_bytes < out.size())
            std::memcpy(out.data() + packed_bytes, direct_.data() + first_, out.size() - packed_bytes);
        return true;
    }
};

} // namespace temp_recomp
