// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <array>
#include <bit>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>

namespace temp_recomp {

class AudioGpMemory {
    std::array<uint32_t, 0x1000> x_{};
    std::array<uint32_t, 0x800> y_{};
    std::array<uint32_t, 0x1000> program_{};

    static std::span<uint32_t> Range(std::span<uint32_t> bank, uint32_t offset, uint32_t count) {
        if (offset > bank.size() || count > bank.size() - offset)
            throw std::out_of_range("GP transfer crosses a DSP memory bank");
        return bank.subspan(offset, count);
    }

public:
    enum class Space { X, Y, Program };
    static constexpr uint32_t kMixBase = 0x1400;
    static constexpr uint32_t kMixWords = 0x400;
    static constexpr uint32_t kYBase = 0x1800;
    static constexpr uint32_t kProgramBase = 0x2800;
    static constexpr uint32_t kAddressEnd = 0x3800;

    uint32_t& Word(Space space, uint32_t address) {
        switch (space) {
        case Space::X:
            if (address < x_.size()) return x_[address];
            if (address >= kMixBase && address < kYBase) return x_[address - kMixBase + x_.size() - kMixWords];
            break;
        case Space::Y:
            if (address < y_.size()) return y_[address];
            break;
        case Space::Program:
            if (address < program_.size()) return program_[address];
            break;
        }
        throw std::out_of_range("GP DSP memory address exceeds its bank");
    }

    std::span<uint32_t> DmaWords(uint32_t address, uint32_t count) {
        if (address < x_.size()) return Range(x_, address, count);
        if (address >= kMixBase && address < kYBase) {
            // Both DSP X address windows name the same mixer storage.
            auto mix = std::span(x_).last<kMixWords>();
            return Range(mix, address - kMixBase, count);
        }
        if (address >= kYBase && address < kYBase + y_.size()) return Range(y_, address - kYBase, count);
        if (address >= kProgramBase && address < kAddressEnd) return Range(program_, address - kProgramBase, count);
        throw std::out_of_range("GP transfer names an unmapped DSP address");
    }
};

class AudioGpScratchDma {
    static constexpr uint32_t kStop = 0x4000;
    static constexpr uint32_t kAddressMask = kStop - 1;
    static constexpr uint32_t kWordMask = 0xffffffu;
    static constexpr uint32_t kWordBytes = sizeof(uint32_t);

    AudioGpMemory& memory_;
    std::span<uint8_t> scratch_;

    std::span<uint8_t> ScratchRange(uint64_t offset, uint64_t bytes) const {
        if (offset > scratch_.size() || bytes > scratch_.size() - offset)
            throw std::out_of_range("GP DMA scratch range crosses its allocation");
        return scratch_.subspan(size_t(offset), size_t(bytes));
    }

    template<bool ToScratch>
    static void CopyWord(uint32_t& word, uint8_t* bytes) {
        static_assert(std::endian::native == std::endian::little);
        if constexpr (ToScratch) {
            const uint32_t encoded = word & kWordMask;
            std::memcpy(bytes, &encoded, sizeof(encoded));
        } else {
            std::memcpy(&word, bytes, sizeof(word));
            word &= kWordMask;
        }
    }

    template<bool ToScratch>
    static uint32_t CopyRing(std::span<uint32_t> words, std::span<uint8_t> ring, uint32_t offset) {
        if (offset >= ring.size()) offset = 0;
        for (auto& word : words) {
            if (ring.size() - offset >= kWordBytes) {
                CopyWord<ToScratch>(word, ring.data() + offset);
                offset += kWordBytes;
                if (offset == ring.size()) offset = 0;
                continue;
            }
            // A sample can straddle the boundary, including rings smaller than one word.
            std::array<uint8_t, kWordBytes> split{};
            if constexpr (ToScratch) CopyWord<true>(word, split.data());
            for (auto& byte : split) {
                if constexpr (ToScratch) ring[offset] = byte;
                else byte = ring[offset];
                if (++offset == ring.size()) offset = 0;
            }
            if constexpr (!ToScratch) CopyWord<false>(word, split.data());
        }
        return offset;
    }

public:
    AudioGpScratchDma(AudioGpMemory& memory, std::span<uint8_t> scratch) : memory_(memory), scratch_(scratch) {}

    void BindScratch(std::span<uint8_t> scratch) noexcept { scratch_ = scratch; }

    uint32_t TransferNode(uint32_t address) {
        auto node = memory_.DmaWords(address, 7);
        const uint32_t next = node[0], control = node[1], count = node[2];
        const uint32_t destination = node[3], offset = node[4], base = node[5];
        if (next > (kStop | kAddressMask) || node[6] > kWordMask)
            throw std::invalid_argument("Invalid GP scratch DMA descriptor");
        // Qualified linear and circular scratch modes use unpacked 24-bit words.
        // Other formats, FIFO endpoints and interleaved transfers have separate semantics.
        switch (control) {
        case 0x49e2: case 0x59e0: case 0x59e2: {
            auto words = memory_.DmaWords(destination, count);
            auto bytes = ScratchRange(uint64_t(base) + offset, uint64_t(count) * kWordBytes);
            for (size_t i = 0; i < words.size(); ++i) {
                if (control & 2) CopyWord<true>(words[i], bytes.data() + i * kWordBytes);
                else CopyWord<false>(words[i], bytes.data() + i * kWordBytes);
            }
            break;
        }
        case 0x4bd0: case 0x4bd2: case 0x59d2: {
            auto words = memory_.DmaWords(destination, count);
            auto ring = ScratchRange(base, uint64_t(node[6]) + 1);
            node[4] = control & 2 ? CopyRing<true>(words, ring, offset) : CopyRing<false>(words, ring, offset);
            break;
        }
        default:
            throw std::invalid_argument("Unsupported GP scratch DMA control word");
        }
        return next;
    }

    uint32_t TransferChain(uint32_t next) {
        std::bitset<AudioGpMemory::kAddressEnd> visited;
        while (next <= kAddressMask) {
            if (next >= visited.size() || visited.test(next))
                throw std::invalid_argument("Invalid or cyclic GP scratch DMA chain");
            visited.set(next);
            next = TransferNode(next);
        }
        if (next > (kStop | kAddressMask)) throw std::invalid_argument("Invalid GP scratch DMA chain end");
        return next;
    }
};

} // namespace temp_recomp
