#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace temp_recomp {

class SubmittedFrameResources {
public:
    void Seal(uint64_t completion_fence, size_t entries) noexcept {
        fence_ = entries ? completion_fence : 0;
        entries_ = entries;
    }

    void Reset() noexcept { Seal(0, 0); }

    bool Ready(uint64_t completed, size_t entries) const noexcept {
        return fence_ && completed != std::numeric_limits<uint64_t>::max() &&
               fence_ <= completed && entries_ == entries;
    }

    // The caller must exclude the active slot, which may record new GPU uses.
    template<class Owners>
    void RetireCompleted(uint64_t completed, Owners& owners) noexcept {
        if (!Ready(completed, owners.size())) return;
        owners.clear();
        Reset();
    }

private:
    uint64_t fence_ = 0;
    size_t entries_ = 0;
};

} // namespace temp_recomp
