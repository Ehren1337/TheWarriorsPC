// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace temp_recomp {

// The 3925 DirectSound loader keeps one scratch image for the bootstrap,
// effect bank, and working memory. The effect descriptor uses the Xbox CPU
// addresses of the DSP program, X/Y memories, and guest scratch allocation.
class AudioGpEffects3925 {
    static constexpr uint32_t kHeader = 0x800;
    static constexpr uint32_t kPayload = 0x818;
    static constexpr uint32_t kScratchHeap = 0xc000;
    static constexpr uint32_t kScratchPages = 0x204;
    static constexpr uint32_t kPageBytes = 4096;
    static constexpr uint32_t kProgramBytes = 0x4000;
    static constexpr uint32_t kParameterBytes = 0x3e00;
    static constexpr uint32_t kYMemoryBytes = 0x2000;
    static constexpr uint32_t kDescriptorHeaderBytes = 8;
    static constexpr uint32_t kEffectRecordBytes = 32;
    static constexpr uint32_t kKeyBytes = 8;
    static constexpr uint32_t kIdleRange = 0x8000;
    static constexpr uint32_t kCommand = kHeader + 16;
    static constexpr uint32_t kProgramAddress = 0xfe83a000;
    static constexpr uint32_t kParameterAddress = 0xfe830200;
    static constexpr uint32_t kYMemoryAddress = 0xfe836000;

    std::vector<uint8_t> owned_scratch_;
    std::span<uint8_t> external_scratch_;
    std::vector<uint8_t> descriptor_;
    uint32_t parameters_at_ = 0;
    uint32_t parameters_end_ = 0;
    uint32_t pending_at_ = kIdleRange;
    uint32_t pending_bytes_ = 0;

    AudioGpEffects3925() = default;

    static uint32_t Read(std::span<const uint8_t> bytes, uint32_t at) {
        return uint32_t(bytes[at]) | uint32_t(bytes[at + 1]) << 8 |
               uint32_t(bytes[at + 2]) << 16 | uint32_t(bytes[at + 3]) << 24;
    }

    static void Write(std::span<uint8_t> bytes, uint32_t at, uint32_t word) {
        for (unsigned b = 0; b < 4; ++b) bytes[at + b] = uint8_t(word >> (b * 8));
    }

    static bool Contains(uint32_t begin, uint32_t end, uint32_t at, uint32_t size) noexcept {
        return begin <= at && at <= end && size <= end - at;
    }

    bool ParameterOffset(uint32_t effect, uint32_t offset, std::size_t bytes, uint32_t& address) const {
        if (descriptor_.empty() || effect >= Read(descriptor_, 0) || bytes > UINT32_MAX) return false;
        const auto record = kDescriptorHeaderBytes + effect * kEffectRecordBytes;
        const auto capacity = Read(descriptor_, record + 12);
        if (!Contains(0, capacity, offset, uint32_t(bytes))) return false;
        address = Read(descriptor_, record + 8) + offset;
        return true;
    }

public:
    AudioGpEffects3925(const AudioGpEffects3925&) = delete;
    AudioGpEffects3925& operator=(const AudioGpEffects3925&) = delete;
    AudioGpEffects3925(AudioGpEffects3925&&) noexcept = default;
    AudioGpEffects3925& operator=(AudioGpEffects3925&&) noexcept = default;

    // Decode uses the source library's key-table and program routines. A new
    // image owns its bytes before either callback runs, so failure cannot
    // publish a descriptor or replace an active processor's scratch.
    template<class Decode>
    static AudioGpEffects3925 Prepare(std::span<const uint8_t> boot, std::span<const uint8_t> image,
                                      uint32_t guest_scratch, Decode& decode) {
        return PrepareWith(boot, image, decode, [&](auto& result, uint32_t size) {
            result.owned_scratch_.resize(size);
            return guest_scratch;
        });
    }

    // Allocate returns the guest address and its backing. The caller retains
    // ownership of that backing until the DSP and descriptor are retired.
    template<class Decode, class Allocate>
    static AudioGpEffects3925 PrepareIn(std::span<const uint8_t> boot, std::span<const uint8_t> image,
                                        Decode& decode, Allocate allocate) {
        return PrepareWith(boot, image, decode, [&](auto& result, uint32_t bytes) {
            auto [address, storage] = allocate(bytes);
            result.external_scratch_ = storage;
            return address;
        });
    }

private:
    template<class Decode, class PrepareScratch>
    static AudioGpEffects3925 PrepareWith(std::span<const uint8_t> boot, std::span<const uint8_t> image,
                                          Decode& decode, PrepareScratch prepare_scratch) {
        if (boot.empty() || boot.size() > kHeader || (boot.size() & 3) ||
            image.size() < kPayload + kDescriptorHeaderBytes || image.size() > kScratchHeap)
            throw std::invalid_argument("Invalid older GP bootstrap or effects image");
        const uint64_t program_bytes = uint64_t(Read(image, 0x804)) * 4;
        const uint64_t parameter_bytes = uint64_t(Read(image, 0x80c)) * 4;
        const uint64_t parameter_at = kPayload + program_bytes;
        const uint64_t descriptor_at = parameter_at + parameter_bytes;
        if (program_bytes + boot.size() > kProgramBytes || parameter_bytes > kParameterBytes ||
            parameter_at != Read(image, 0x808) || descriptor_at + kDescriptorHeaderBytes > image.size())
            throw std::invalid_argument("Older GP program or parameter bank is out of range");

        const uint32_t descriptor_start = uint32_t(descriptor_at);
        const uint32_t count = Read(image, descriptor_start);
        const uint32_t heap_bytes = Read(image, descriptor_start + 4);
        const uint64_t records_end = descriptor_at + kDescriptorHeaderBytes + uint64_t(count) * kEffectRecordBytes;
        if (!count || records_end + uint64_t(count) * kKeyBytes != image.size())
            throw std::invalid_argument("Older GP effect table or key table is out of range");
        constexpr uint32_t max_heap_bytes = kScratchPages * kPageBytes - kScratchHeap;
        if (heap_bytes > max_heap_bytes || (heap_bytes & (kPageBytes - 1)) != 0)
            throw std::invalid_argument("Older GP scratch allocation is out of range");

        uint32_t next_program = kPayload;
        const uint32_t records_at = descriptor_start + kDescriptorHeaderBytes;
        for (uint32_t i = 0; i < count; ++i) {
            const auto at = records_at + i * kEffectRecordBytes;
            const auto length = Read(image, at + 4);
            if (Read(image, at) != next_program || (length & 3) || !length ||
                !Contains(kPayload, uint32_t(parameter_at), next_program, length) ||
                !Contains(uint32_t(parameter_at), descriptor_start, Read(image, at + 8), Read(image, at + 12)) ||
                !Contains(0, kYMemoryBytes, Read(image, at + 16), Read(image, at + 20)) ||
                !Contains(kScratchHeap, kScratchHeap + heap_bytes, Read(image, at + 24), Read(image, at + 28)))
                throw std::invalid_argument("Older GP effect record is out of range");
            next_program += length;
        }
        // The final program can be followed by padding up to the parameter bank.

        AudioGpEffects3925 result;
        result.parameters_at_ = uint32_t(parameter_at);
        result.parameters_end_ = descriptor_start;
        const auto size = kScratchHeap + heap_bytes;
        const auto guest_scratch = prepare_scratch(result, size);
        auto scratch = result.Scratch();
        if (!guest_scratch || uint64_t(guest_scratch) + size > uint64_t(UINT32_MAX) + 1 || scratch.size() != size)
            throw std::invalid_argument("Older GP scratch backing is out of range");
        std::fill(scratch.begin(), scratch.end(), uint8_t(0));
        std::copy(boot.begin(), boot.end(), scratch.begin());
        std::copy(image.begin() + kHeader, image.end(), scratch.begin() + kHeader);
        Write(scratch, kCommand, 0);

        auto keys = scratch.subspan(std::size_t(records_end), std::size_t(count) * kKeyBytes);
        decode.KeyTable(keys);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t at = records_at + i * kEffectRecordBytes;
            const uint32_t program = Read(image, at);
            decode.Program(std::span<const uint8_t, kKeyBytes>(keys.data() + i * kKeyBytes, kKeyBytes),
                           scratch.subspan(program, Read(image, at + 4)));
            Write(scratch, at, kProgramAddress + uint32_t(boot.size()) + program - kPayload);
            Write(scratch, at + 8, kParameterAddress + Read(image, at + 8) - uint32_t(parameter_at));
            Write(scratch, at + 16, kYMemoryAddress + Read(image, at + 16));
            Write(scratch, at + 24, guest_scratch + Read(image, at + 24));
        }
        // The title's descriptor stays stable even if the processor changes
        // the copy embedded in its scratch storage.
        result.descriptor_.assign(scratch.begin() + descriptor_start, scratch.begin() + records_end);
        Write(scratch, kCommand, 3);
        return result;
    }

public:
    std::span<uint8_t> Scratch() noexcept {
        return external_scratch_.empty() ? std::span<uint8_t>(owned_scratch_) : external_scratch_;
    }
    std::span<const uint8_t> Descriptor() const noexcept { return descriptor_; }

    // The caller serializes CPU calls and DSP blocks. Reads access the DSP's
    // live X memory, which can differ from the staged bank in scratch.
    template<class ReadLive>
    bool ReadParameters(uint32_t effect, uint32_t offset, std::span<uint8_t> bytes, ReadLive read_live) const {
        uint32_t address;
        return ParameterOffset(effect, offset, bytes.size(), address) && (bytes.empty() || read_live(address, bytes));
    }

    template<class WriteLive>
    bool WriteParameters(uint32_t effect, uint32_t offset, std::span<const uint8_t> bytes,
                         bool immediate, WriteLive write_live) {
        uint32_t address;
        if (!ParameterOffset(effect, offset, bytes.size(), address)) return false;
        if (bytes.empty()) return true;
        const uint32_t at = parameters_at_ + address - kParameterAddress;
        const uint32_t size = uint32_t(bytes.size());
        if (immediate) {
            if (!write_live(address, bytes)) return false;
        } else {
            uint32_t extend = size;
            if (pending_at_ != kIdleRange) {
                // The SDK accounts for gaps on either side and appends the
                // full write length for overlapping writes.
                if (at > pending_at_ + pending_bytes_) extend = at + size - pending_at_ - pending_bytes_;
                else if (at + size < pending_at_) extend = pending_at_ - at;
            }
            const uint32_t begin = std::min(at, pending_at_);
            const uint32_t length = pending_bytes_ + extend;
            if (!Contains(parameters_at_, parameters_end_, begin, length)) return false;
            pending_at_ = begin;
            pending_bytes_ = length;
        }
        std::copy(bytes.begin(), bytes.end(), Scratch().begin() + at);
        return true;
    }

    enum class CommitResult { Idle, Busy, Queued, Invalid };

    bool CommandPending() noexcept { return Read(Scratch(), kCommand) != 0; }

    CommitResult CommitParameters(uint32_t explicit_at = 0, uint32_t explicit_bytes = 0) noexcept {
        const auto at = explicit_bytes ? explicit_at : pending_at_;
        const auto bytes = explicit_bytes ? explicit_bytes : pending_bytes_;
        if (!bytes) return CommitResult::Idle;
        if (!Contains(parameters_at_, parameters_end_, at, bytes)) return CommitResult::Invalid;
        auto scratch = Scratch();
        if (Read(scratch, kCommand)) return CommitResult::Busy;
        Write(scratch, kHeader, at / 4 - Read(scratch, kHeader + 4) - kPayload / 4);
        Write(scratch, kHeader + 8, at);
        Write(scratch, kHeader + 12, bytes / 4);
        Write(scratch, kCommand, 2);
        pending_at_ = kIdleRange;
        pending_bytes_ = 0;
        return CommitResult::Queued;
    }
};

}  // namespace temp_recomp
