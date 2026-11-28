#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>

namespace temp_recomp {

class TargetFrameUsage {
public:
    TargetFrameUsage() = default;
    TargetFrameUsage(const TargetFrameUsage&) = delete;
    TargetFrameUsage& operator=(const TargetFrameUsage&) = delete;

    void Record(uint32_t address, bool depth, uint64_t frame) {
        auto& recent = recent_[depth];
        if (!recent.frame || recent.address != address) {
            recent = {address, &frames_[address]};
        }
        *recent.frame = frame;
    }

    void Forget(uint32_t address) {
        for (auto& recent : recent_) {
            if (recent.address == address) recent.frame = nullptr;
        }
        frames_.erase(address);
    }

    uint64_t LastFrame(uint32_t address) const {
        const auto it = frames_.find(address);
        return it == frames_.end() ? 0 : it->second;
    }

private:
    struct Recent {
        uint32_t address = 0;
        uint64_t* frame = nullptr;
    };

    // Rehashing preserves references to mapped values. Forget invalidates both
    // recent entries before erasing their shared address from the history.
    std::unordered_map<uint32_t, uint64_t> frames_;
    std::array<Recent, 2> recent_{};
};

} // namespace temp_recomp
