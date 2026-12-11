// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include "gp_cpu.h"
#include "../audio_gp_mix.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>

namespace temp_recomp {

class AudioGpPorts {
    static constexpr uint32_t kStartFrame = 2, kDmaEnd = 1u << 7;
    static constexpr uint32_t kFrozen = 8, kRunning = 16, kStopped = 32;
    AudioGpScratchDma dma_;
    uint32_t next_ = 0;
    uint32_t start_ = 0;
    uint32_t control_ = 0;
    uint32_t interrupts_ = 0;
    uint32_t cycles_ = 0;
    uint32_t timer_mask_ = 0xffffff;
    uint32_t timer_enabled_ = 0;
    uint32_t timer_unit_ = 0;
    unsigned pending_ = 0;
    bool halted_ = false;

public:
    AudioGpPorts(AudioGpMemory& memory, std::span<uint8_t> scratch) : dma_(memory, scratch) {}

    void BeginFrame() noexcept {
        halted_ = false;
        interrupts_ |= kStartFrame;
    }

    bool Halted() const noexcept { return halted_; }

    void BindScratch(std::span<uint8_t> scratch) {
        if (pending_ || !halted_) throw std::logic_error("GP scratch changed during execution");
        dma_.BindScratch(scratch);
    }

    void AdvanceInstruction() {
        cycles_ += 2;
        if (pending_ && !(control_ & kFrozen) && !--pending_) {
            const bool has_node = (next_ & 0x4000) == 0;
            next_ = dma_.TransferChain(next_);
            if (has_node) interrupts_ |= kDmaEnd;
            control_ = (control_ & ~kRunning) | kStopped;
        }
    }

    uint32_t Read(uint32_t address) const {
        switch (address) {
        case 0xffffb3: return timer_enabled_ && timer_unit_ ? cycles_ & timer_mask_ : 0;
        case 0xffffc5: return interrupts_;
        case 0xffffd4: return next_;
        case 0xffffd5: return start_;
        case 0xffffd6: return control_;
        case 0xffffd7: return 0; // Manual DMA configuration is the supported mode.
        default: throw std::invalid_argument("Unsupported GP peripheral read");
        }
    }

    void Write(uint32_t address, uint32_t value) {
        switch (address) {
        case 0xffffb0:
            if (value > 1) throw std::invalid_argument("Unsupported GP timer control");
            timer_enabled_ = value;
            return;
        case 0xffffb1:
            if (value != 1) throw std::invalid_argument("Unsupported GP timer unit");
            timer_unit_ = value;
            return;
        case 0xffffb2: timer_mask_ = value; return;
        case 0xffffc4:
            if (value != 1) throw std::invalid_argument("Unsupported GP frame control");
            halted_ = true;
            return;
        case 0xffffc5: interrupts_ &= ~value; return;
        case 0xffffd4: next_ = value; return;
        case 0xffffd5: start_ = value; return;
        case 0xffffd6:
            switch (value) {
            case 1:
                if (pending_) throw std::invalid_argument("GP DMA start while a transfer is pending");
                control_ = (control_ & ~kStopped) | kRunning;
                // The issue and completion states occur at separate instruction
                // boundaries. Status reads observe them without advancing DMA.
                pending_ = 2;
                return;
            case 2:
                pending_ = 0;
                control_ = (control_ & ~kRunning) | kStopped;
                return;
            case 3: control_ |= kFrozen; return;
            case 4: control_ &= ~kFrozen; return;
            default: throw std::invalid_argument("Unsupported GP DMA command");
            }
        case 0xffffd7:
            if (!value) return;
            throw std::invalid_argument("Unsupported GP DMA configuration");
        default: throw std::invalid_argument("Unsupported GP peripheral write");
        }
    }
};

class AudioGpProcessor {
    static constexpr uint32_t kBlockInstructionLimit = 120000;
    static constexpr uint32_t kBootstrapBytes = 0x800;
    AudioGpMemory memory_;
    AudioGpPorts ports_;
    AudioGpCpu<AudioGpPorts> cpu_;

public:
    using Output = std::array<uint32_t, kAudioGpOutputWords>;

    explicit AudioGpProcessor(std::span<uint8_t> scratch) :
        ports_(memory_, scratch), cpu_(memory_, ports_) {
        if (scratch.size() < kBootstrapBytes) throw std::out_of_range("Missing GP program bootstrap");
        auto program = memory_.DmaWords(AudioGpMemory::kProgramBase, kBootstrapBytes / 4);
        std::memcpy(program.data(), scratch.data(), kBootstrapBytes);
        for (auto& word : program) word &= 0xffffff;
    }

    AudioGpProcessor(const AudioGpProcessor&) = delete;
    AudioGpProcessor& operator=(const AudioGpProcessor&) = delete;

    uint32_t Position() const noexcept { return cpu_.Position(); }

    uint32_t ReadX(unsigned address) { return memory_.DmaWords(address, 1)[0]; }
    uint32_t ReadProgram(unsigned address) {
        if (address >= 0x1000) throw std::out_of_range("GP program address exceeds memory");
        return memory_.DmaWords(AudioGpMemory::kProgramBase + address, 1)[0];
    }

    void BindScratch(std::span<uint8_t> scratch) { ports_.BindScratch(scratch); }

    bool ReadXBytes(uint32_t offset, std::span<uint8_t> result) {
        auto bytes = std::as_bytes(memory_.DmaWords(0, 0x1000));
        if (offset > bytes.size() || result.size() > bytes.size() - offset) return false;
        if (!result.empty()) std::memcpy(result.data(), bytes.data() + offset, result.size());
        return true;
    }

    bool WriteXBytes(uint32_t offset, std::span<const uint8_t> source) {
        auto words = memory_.DmaWords(0, 0x1000);
        auto bytes = std::as_writable_bytes(words);
        if (offset > bytes.size() || source.size() > bytes.size() - offset) return false;
        if (!source.empty()) {
            std::memcpy(bytes.data() + offset, source.data(), source.size());
            const size_t last = (offset + source.size() - 1) / sizeof(uint32_t);
            for (size_t word = offset / sizeof(uint32_t); word <= last; ++word) words[word] &= 0xffffff;
        }
        return true;
    }

    // One 32-frame block runs about 21,600 DSP instructions. Inlining the
    // interpreter into this loop removes per-instruction call overhead.
    __attribute__((flatten)) void RunBlock(const AudioGpMixBlock::Words& source, Output& output) {
        static_assert(kAudioGpBinCount * kAudioGpFrameSamples == AudioGpMemory::kMixWords);
        auto mix = memory_.DmaWords(AudioGpMemory::kMixBase, AudioGpMemory::kMixWords);
        for (unsigned bin = 0; bin < source.size(); ++bin)
            std::copy(source[bin].begin(), source[bin].end(), mix.begin() + bin * kAudioGpFrameSamples);
        ports_.BeginFrame();
        for (uint32_t steps = 0; !ports_.Halted(); ++steps) {
            if (steps >= kBlockInstructionLimit) throw std::runtime_error("GP program did not complete its audio block");
            cpu_.Step();
            ports_.AdvanceInstruction();
        }
        std::copy_n(mix.begin(), output.size(), output.begin());
    }
};

} // namespace temp_recomp
