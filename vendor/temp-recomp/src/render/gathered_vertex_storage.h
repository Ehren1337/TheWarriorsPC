#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace temp_recomp {

// Most draws borrow existing rows. A single gathered stream needs one vector;
// allocate the full slot table only when the draw actually gathers several.
class GatheredVertexStorage {
    using Buffer = std::vector<uint8_t>;
    using Slots = std::array<Buffer, 16>;
    static constexpr unsigned kUnused = 16;
    unsigned slot_ = kUnused;
    Buffer first_;
    std::unique_ptr<Slots> slots_;

    void Expand() {
        if (slots_) return;
        auto storage = std::make_unique<Slots>();
        if (slot_ != kUnused) (*storage)[slot_] = std::move(first_);
        slots_ = std::move(storage);
        slot_ = kUnused;
    }

public:
    GatheredVertexStorage() = default;
    GatheredVertexStorage(const GatheredVertexStorage& other)
        : slot_(other.slot_), first_(other.first_),
          slots_(other.slots_ ? std::make_unique<Slots>(*other.slots_) : nullptr) {}
    GatheredVertexStorage& operator=(const GatheredVertexStorage& other) {
        if (this != &other) *this = GatheredVertexStorage(other);
        return *this;
    }
    GatheredVertexStorage(GatheredVertexStorage&& other) noexcept
        : slot_(std::exchange(other.slot_, kUnused)), first_(std::move(other.first_)), slots_(std::move(other.slots_)) {}
    GatheredVertexStorage& operator=(GatheredVertexStorage&& other) noexcept {
        if (this != &other) {
            slot_ = std::exchange(other.slot_, kUnused);
            first_ = std::move(other.first_);
            slots_ = std::move(other.slots_);
        }
        return *this;
    }

    uint32_t AllocatedSlots() const noexcept {
        if (!slots_) return slot_ == kUnused || !first_.capacity() ? 0 : (1u << slot_);
        uint32_t result = 0;
        for (unsigned slot = 0; slot < slots_->size(); ++slot)
            if ((*slots_)[slot].capacity()) result |= 1u << slot;
        return result;
    }
    bool Empty() const noexcept {
        if (!first_.empty()) return false;
        if (slots_) for (const auto& buffer : *slots_) if (!buffer.empty()) return false;
        return true;
    }

    // Capture reserves metadata before taking any producer-owned allocations.
    void Prepare(uint32_t mask) { if (mask & (mask - 1)) Expand(); }
    const Buffer& operator[](unsigned slot) const noexcept {
        static const Buffer empty;
        if (slots_) return (*slots_)[slot];
        return slot == slot_ ? first_ : empty;
    }
    Buffer& operator[](unsigned slot) {
        if (!slots_ && (slot_ == kUnused || slot_ == slot)) {
            slot_ = slot;
            return first_;
        }
        Expand();
        return (*slots_)[slot];
    }
};

} // namespace temp_recomp
