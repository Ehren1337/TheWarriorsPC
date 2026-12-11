#pragma once

// Display geometry adapted from the bundled runtime's app/settings.cpp.
// See vendor/licenses/XboxXBERecomp/LICENSE for its existing MIT notice.
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <mutex>

namespace temp_recomp {

struct DisplayShape {
    bool wide;
    float widen;
    float target;
};

inline DisplayShape ComputeDisplayShape(uint32_t width, uint32_t height,
                                       float chosen_aspect, bool ultrawide) noexcept {
    constexpr float standard = 16.0f / 9.0f;
    const bool wide = width * 2 >= height * 3;
    const float aspect = chosen_aspect ? chosen_aspect : (height ? float(width) / float(height) : standard);
    const float widen = wide && ultrawide ? std::clamp(aspect / standard, 1.0f, 4.0f) : 1.0f;
    return {wide, widen, wide ? widen * standard : 4.0f / 3.0f};
}

// Unchanged choices only load atomics. Writers publish the keys and shape
// together, including when settings move back to a previously seen choice.
class DisplayShapeCache {
    std::mutex update_;
    std::atomic<uint64_t> sequence_{0}, output_key_{0}, shape_{0};
    std::atomic<uint32_t> choice_key_{0};

    static uint64_t Pack(DisplayShape value) noexcept {
        // The widening factor is positive. Use its sign bit for the wide flag.
        const auto widen = std::bit_cast<uint32_t>(value.widen) | (uint32_t(value.wide) << 31);
        return uint64_t(std::bit_cast<uint32_t>(value.target)) << 32 | widen;
    }

    static DisplayShape Unpack(uint64_t shape) noexcept {
        const auto widen = static_cast<uint32_t>(shape);
        return {bool(widen >> 31), std::bit_cast<float>(widen & 0x7fffffffu),
                std::bit_cast<float>(static_cast<uint32_t>(shape >> 32))};
    }

    bool Matches(uint64_t output, uint32_t choice) const noexcept {
        return output_key_.load() == output && choice_key_.load() == choice;
    }

public:
    template<class Resolve>
    DisplayShape Get(uint64_t output, uint32_t choice, Resolve&& resolve) {
        const auto sequence = sequence_.load();
        if (sequence && !(sequence & 1) && Matches(output, choice)) {
            const auto result = shape_.load();
            if (sequence_.load() == sequence)
                return Unpack(result);
        }

        const std::lock_guard lock(update_);
        const auto current = sequence_.load();
        if (current && Matches(output, choice))
            return Unpack(shape_.load());
        const auto result = resolve();
        // Sequentially consistent publication keeps the two key reads and
        // result within the validated even sequence on the fast path.
        sequence_.store(current + 1);
        output_key_.store(output);
        choice_key_.store(choice);
        shape_.store(Pack(result));
        sequence_.store(current + 2);
        return result;
    }
};

} // namespace temp_recomp
