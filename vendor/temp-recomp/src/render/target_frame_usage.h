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

    // Color, depth and differently sized views at the same address share the
    // last-use frame. Each live target holds one reference to that history.
    void Retain(uint32_t address, uint64_t frame) {
        auto& entry = frames_.try_emplace(address, History{frame, 0}).first->second;
        ++entry.targets;
    }

    void Record(uint32_t address, bool depth, uint64_t frame) {
        auto& recent = recent_[depth];
        if (!recent.frame || recent.address != address) {
            const auto it = frames_.find(address);
            if (it == frames_.end()) return;
            recent = {address, &it->second.frame};
        }
        *recent.frame = frame;
    }

    void Release(uint32_t address) {
        const auto it = frames_.find(address);
        if (it == frames_.end() || --it->second.targets) return;
        for (auto& recent : recent_) {
            if (recent.address == address) recent.frame = nullptr;
        }
        frames_.erase(it);
    }

    void Clear() {
        recent_ = {};
        frames_.clear();
    }

    uint64_t LastFrame(uint32_t address) const {
        const auto it = frames_.find(address);
        return it == frames_.end() ? 0 : it->second.frame;
    }

private:
    struct Recent {
        uint32_t address = 0;
        uint64_t* frame = nullptr;
    };

    struct History {
        uint64_t frame = 0;
        uint32_t targets = 0;
    };

    // Rehashing preserves references to mapped values. Final release invalidates
    // both recent entries before erasing their shared address from the history.
    std::unordered_map<uint32_t, History> frames_;
    std::array<Recent, 2> recent_{};
};

} // namespace temp_recomp
