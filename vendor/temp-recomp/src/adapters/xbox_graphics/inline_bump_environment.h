#pragma once

#include "../../render/xbox_fragment_values.h"

namespace xdk {

// Keep effective GPU words separate from the game's API texture-state table.
// Bump stages 1..3 consume coordinates from the previous texture stage.
class InlineBumpEnvironment {
    std::array<std::array<uint32_t, 6>, 3> words_{};
    std::array<uint8_t, 3> written_{};
public:
    void Reset() noexcept { written_.fill(0); }

    void Write(unsigned stage, unsigned component, uint32_t value) noexcept {
        words_[stage - 1][component] = value;
        written_[stage - 1] |= uint8_t(1u << component);
    }

    void ApiWrite(unsigned stage, unsigned component) noexcept {
        if (stage) written_[stage - 1] &= uint8_t(~(1u << component));
    }

    temp_recomp::XboxBumpEnvironment Decode(unsigned stage, std::span<const uint32_t, 6> api) const {
        if (!stage || !written_[stage - 1]) return temp_recomp::DecodeXboxBumpEnvironment(api);

        std::array<uint32_t, 6> effective;
        const auto mask = written_[stage - 1];
        for (size_t word = 0; word < effective.size(); ++word)
            effective[word] = mask & (1u << word) ? words_[stage - 1][word] : api[word];
        return temp_recomp::DecodeXboxBumpEnvironment(effective);
    }
};

} // namespace xdk
