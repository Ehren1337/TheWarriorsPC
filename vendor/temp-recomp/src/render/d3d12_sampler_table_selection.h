/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from the project's bundled runtime/gpu/sampler_table.h.
// One immutable native sampler table, scoped to the backend's current heap.
#pragma once
#include "native_sampler.h"
#include <array>
#include <cstring>
#include <memory>
#include <type_traits>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace gpu {
class SamplerTableSelection {
    using Samplers = std::array<SamplerState, 4>;
    using Levels = std::array<uint32_t, 4>;
    struct Selection {
        Samplers samplers{};
        Levels levels{};
        uint32_t shadows = 0, anisotropy = 0, slot = 0;
        bool clamp = false, valid = false;
    };
    Selection latest_;
    static constexpr size_t kOlderSelections = 7;
    std::unique_ptr<std::array<Selection, kOlderSelections>> older_;
    size_t next_ = 0;

    static bool SameSamplers(const Samplers& current_samplers, const Samplers& remembered_samplers) noexcept {
#if defined(__SSE2__) || defined(_M_X64)
        // Compare the complete object representation. These 16-byte loads
        // stay inside the arrays and preserve every float payload bit.
        static_assert(sizeof(Samplers) % 16 == 0);
        const auto* current = reinterpret_cast<const unsigned char*>(current_samplers.data());
        const auto* remembered = reinterpret_cast<const unsigned char*>(remembered_samplers.data());
        auto difference = _mm_setzero_si128();
        for (size_t offset = 0; offset < sizeof(Samplers); offset += 16) {
            const auto a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(current + offset));
            const auto b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(remembered + offset));
            difference = _mm_or_si128(difference, _mm_xor_si128(a, b));
        }
        return _mm_movemask_epi8(_mm_cmpeq_epi8(difference, _mm_setzero_si128())) == 0xffff;
#else
        return std::memcmp(current_samplers.data(), remembered_samplers.data(), sizeof(Samplers)) == 0;
#endif
    }
public:
    explicit SamplerTableSelection(bool history = false) {
        if (history) older_ = std::make_unique<std::array<Selection, kOlderSelections>>();
    }
    // SamplerState has no padding. Compare raw bits: NaN payloads and signed
    // zeros are part of the descriptor, and comparison must not perform FP math.
    static_assert(std::is_trivially_copyable_v<SamplerState> && sizeof(SamplerState)==13*sizeof(uint32_t));
    bool Find(const Samplers& samplers, const Levels& levels, uint32_t shadows,
              bool clamp, uint32_t anisotropy, uint32_t& slot) const noexcept {
        const auto selected_levels = SelectLevels(levels, anisotropy);
        const auto matches = [&](const Selection& entry) {
            return entry.valid && entry.shadows == shadows && entry.clamp == clamp &&
                entry.anisotropy == anisotropy && entry.levels == selected_levels &&
                SameSamplers(samplers, entry.samplers);
        };
        if (matches(latest_)) {
            slot = latest_.slot;
            return true;
        }
        if (older_) {
            for (const auto& entry : *older_) {
                if (!matches(entry)) continue;
                slot = entry.slot;
                return true;
            }
        }
        return false;
    }
    void Remember(const Samplers& samplers, const Levels& levels, uint32_t shadows,
                  bool clamp, uint32_t anisotropy, uint32_t slot) noexcept {
        if (older_ && latest_.valid) {
            std::memcpy(&(*older_)[next_], &latest_, sizeof(latest_));
            next_ = (next_ + 1) % older_->size();
        }
        std::memcpy(latest_.samplers.data(), samplers.data(), sizeof(Samplers));
        latest_.levels = SelectLevels(levels, anisotropy);
        latest_.shadows = shadows;
        latest_.clamp = clamp;
        latest_.anisotropy = anisotropy;
        latest_.slot = slot;
        latest_.valid = true;
    }
    // Must accompany every descriptor-heap replacement, including blit rollover.
    // The frame's existing fence-owned heap references retain pending GPU work.
    void Invalidate() noexcept {
        latest_.valid = false;
        if (older_)
            for (auto& entry : *older_) entry.valid = false;
        next_ = 0;
    }

private:
    Levels SelectLevels(const Levels& levels, uint32_t anisotropy) const noexcept {
        if (!older_) return levels;
        // Stage sampler construction only uses mip counts to decide whether
        // the forced anisotropy override can apply.
        if (!anisotropy) return {};
        return {levels[0] > 1, levels[1] > 1, levels[2] > 1, levels[3] > 1};
    }
};
} // namespace gpu
