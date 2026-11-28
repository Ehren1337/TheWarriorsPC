#pragma once
#include <cstddef>
#include <cstdint>

namespace temp_recomp {

// The renderer calls this only on a fresh list, after collecting texture loans.
class D3D12UploadSpare {
    static constexpr uint64_t QuietPresents = 360;
    uint64_t last_pressure_ = 0;
    bool saw_loan_ = false;

public:
    void Borrowed(uint64_t present) noexcept {
        saw_loan_ = true;
        Delayed(present);
    }

    void Delayed(uint64_t present) noexcept { last_pressure_ = present; }

    template<class Arena, class Frame, size_t Count, class Tail>
    bool Adopt(Arena& arena, Frame& active, Frame (&frames)[Count], const Tail& tail,
               uint64_t initial_capacity,
                    uint64_t present, uint64_t completed) noexcept {
        if (!saw_loan_ || present < last_pressure_ || present - last_pressure_ < QuietPresents ||
            completed == UINT64_MAX || !initial_capacity || active.used || !active.upload)
            return false;

        Frame* spare = nullptr;
        for (auto& frame : frames) {
            // Retained scratch buffers may still be useful. Leave their ownership in place.
            if (frame.upload_pages.Count()) return false;
            if (!frame.upload) continue;
            if (!frame.map || frame.fence > completed || frame.used > frame.capacity ||
                frame.capacity != initial_capacity || frame.grow_to != initial_capacity ||
                tail.Limit(frame.upload.Get(), frame.capacity) != frame.capacity)
                return false;
            if (&frame == &active) continue;
            if (spare) return false;
            spare = &frame;
        }
        if (!spare || spare->upload.Get() == active.upload.Get()) return false;
        if (!arena.AdoptMappedBuffer(active.upload, active.map, active.capacity, active.upload_gpu)) return false;
        spare->upload.Reset();
        spare->map = nullptr;
        spare->upload_gpu = 0;
        spare->capacity = spare->grow_to = spare->used = 0;
        return true;
    }
};

}  // namespace temp_recomp

