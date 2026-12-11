#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <type_traits>

namespace temp_recomp {

struct QueuedStateRun {
    uint16_t offset;
    uint16_t size;

    bool Extend(uint16_t next, uint16_t bytes) noexcept {
        const auto total = uint32_t(size) + bytes;
        if (uint32_t(offset) + size != next || total > UINT16_MAX) return false;
        size = uint16_t(total);
        return true;
    }
};

// Stage records in the producer-owned batch. Encoding writes the sent state
// only after all allocations have succeeded. A failed append preserves earlier
// commands and releases any shader owners already staged for this command.
template<class Write, class Commands, class Vertex, class Pixel, class Fixed>
void AppendQueuedState(Write&& write, Commands& commands, Vertex& vertex, Pixel& pixel, Fixed& fixed) {
    const auto command_count = commands.size();
    const auto vertex_count = vertex.size();
    const auto pixel_count = pixel.size();
    const auto fixed_count = fixed.size();
    try {
        write();
    } catch (...) {
        commands.resize(command_count);
        vertex.resize(vertex_count);
        pixel.resize(pixel_count);
        fixed.resize(fixed_count);
        throw;
    }
}


// The producer writes offset/size pairs followed by the complete changed bytes.
// Both standalone state commands and recorded draws consume that same payload.
template<class Updated>
void ApplyQueuedStateDelta(std::span<uint8_t> destination, std::span<const uint8_t> delta,
                           Updated&& updated) {
    while (!delta.empty()) {
        uint32_t header[2];
        if (delta.size() < sizeof(header)) throw std::length_error("Truncated queued state header");
        std::memcpy(header, delta.data(), sizeof(header));
        const auto [offset, size] = header;
        delta = delta.subspan(sizeof(header));
        if (!size || size > delta.size() || offset > destination.size() ||
            size > destination.size() - offset)
            throw std::length_error("Queued state update exceeds its bounds");
        std::memcpy(destination.data() + offset, delta.data(), size);
        updated(offset, size);
        delta = delta.subspan(size);
    }
}

// Queue entries use byte offsets and sizes. Equal slots remain in the worker's
// current state. Adjacent changed slots share a single command payload header.
template<class View, class Equal, class Emit>
void ForChangedQueuedViews(const std::array<View, 4>& sent, const std::array<View, 4>& next,
                           Equal&& equal, Emit&& emit) {
    static_assert(std::is_trivially_copyable_v<View> && sizeof(View) >= 8);
    const auto* previous = reinterpret_cast<const uint8_t*>(sent.data());
    const auto* current = reinterpret_cast<const uint8_t*>(next.data());
    if (equal(previous, current, sizeof(View) * 4)) return;

    unsigned changed = 0;
    for (unsigned index = 0; index < 4; ++index) {
        const auto offset = index * sizeof(View);
        if (!equal(previous + offset, current + offset, sizeof(View))) changed |= 1u << index;
    }
    while (changed) {
        const auto start = std::countr_zero(changed);
        const auto length = std::countr_one(changed >> start);
        const auto offset = start * sizeof(View);
        emit(previous + offset, current + offset, length * sizeof(View));
        changed &= ~(((1u << length) - 1) << start);
    }
}

} // namespace temp_recomp
