#pragma once

#include "native_image.h"
#include "../runtime/core/host_memory_writes.h"
#include "../runtime/physical_allocation_lifetime.h"

#include <array>
#include <new>

namespace temp_recomp {

class DirectImageSignatureReuse {
    using Lifetime = std::shared_ptr<const PhysicalAllocationLifetime>;
    static constexpr size_t SlotCount = 64;
    static constexpr size_t ProofLimit = 512;
    struct Key {
        const uint8_t* data;
        size_t bytes;
        const gpu::ImageReader* reader;
        gpu::ImageDescription description;
        uint64_t layout, revision, epoch;
        uint32_t address, resource;
        bool operator==(const Key&) const = default;
    };
    struct Entry {
        Key key{};
        Lifetime generation;
        std::shared_ptr<const SourceVersionProof> proof;
        gpu::ImageSignature signature{};
        uint64_t frame = 0;
        unsigned repeats = 0;
    };
    std::array<Entry, SlotCount> entries_{};

    static size_t Index(uint32_t address) noexcept {
        return ((address >> 2) ^ (address >> 14) ^ (address >> 25)) & (SlotCount - 1);
    }

public:
    static bool Eligible(const gpu::ImageView& image) noexcept {
        return image.bytes.size() >= 8192 && image.bytes.size() <= 65536 &&
            !(image.description.flags & gpu::ImagePalette) &&
            dynamic_cast<const gpu::DirectGuestImageSignature*>(image.reader);
    }

    template<class CurrentEpoch>
    gpu::ImageSignature Read(const gpu::ImageView& image, const Lifetime& generation,
                             uint64_t epoch, uint64_t frame, CurrentEpoch current_epoch) {
        const Key key{image.bytes.data(), image.bytes.size(), image.reader, image.description,
                      image.layout_token, image.revision, epoch, image.identity, image.resource};
        auto& entry = entries_[Index(key.address)];
        const auto original = [&] { return image.reader->Signature(image); };
        if (!generation || generation->Released()) return original();
        if (entry.generation != generation || entry.key != key) {
            entry = {};
            entry.key = key;
            entry.generation = generation;
        } else if (entry.proof) {
            if (entry.proof->Unchanged(key.data, key.bytes) &&
                current_epoch() == epoch && !generation->Released())
                return {entry.signature.value, 0, entry.signature.complete_content};
            entry.proof.reset();
            entry.repeats = 0;
        }
        gpu::ImageSignature signature{};
        if (entry.repeats >= 2 && entry.frame != frame) {
            bool captured = false;
            std::shared_ptr<const SourceVersionProof> proof;
            try {
                WithLivePhysicalBacking(generation, key.address, key.data, key.bytes, [&] {
                    proof = CaptureHostSourceVersion(key.data, key.bytes, [&] {
                        signature = original();
                        captured = true;
                    });
                    return true;
                });
            } catch (const std::bad_alloc&) {
                // Optional proof metadata must not disable the original read.
            }
            if (!captured) signature = original();
            if (proof && proof->MetadataBytes() <= ProofLimit &&
                current_epoch() == epoch && !generation->Released())
                entry.proof = std::move(proof);
            entry.repeats = 0;
        } else {
            signature = original();
            if (entry.frame != frame) {
                entry.repeats = entry.frame && signature.value == entry.signature.value
                    ? entry.repeats + 1 : 0;
            }
        }
        entry.signature = signature;
        entry.frame = frame;
        return signature;
    }
};

} // namespace temp_recomp

