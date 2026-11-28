#pragma once

#include <cstdint>

namespace temp_recomp {

// Producer-owned sampler publication. The source refresh reports stages it
// changed, and setters report stages they wrote into both copies. Shadow
// comparison is shared by all stages and is checked separately.
class NativeSamplerRefresh {
    std::uint32_t shadow_ = 0;
    std::uint8_t pending_ = 0;
    bool needs_publication_ = true;

public:
    void Invalidate() noexcept { needs_publication_ = true; }

    void Mark(std::uint8_t stages) noexcept { pending_ |= stages; }

    std::uint8_t Required(std::uint8_t refreshed, std::uint32_t shadow) const noexcept {
        if (needs_publication_ || shadow != shadow_) return 0x0f;
        return refreshed | pending_;
    }

    bool NeedsPublication() const noexcept { return needs_publication_; }

    void Accept(std::uint32_t shadow) noexcept {
        shadow_ = shadow;
        pending_ = 0;
        needs_publication_ = false;
    }
};

} // namespace temp_recomp
