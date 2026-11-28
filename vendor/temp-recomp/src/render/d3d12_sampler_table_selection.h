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
#include <type_traits>

namespace gpu {
class SamplerTableSelection {
    std::array<SamplerState,4> samplers_{};
    std::array<uint32_t,4> levels_{};
    uint32_t shadows_=0,anisotropy_=0,slot_=0;
    bool clamp_=false,valid_=false;
public:
    // SamplerState has no padding. Compare raw bits: NaN payloads and signed
    // zeros are part of the descriptor, and comparison must not perform FP math.
    static_assert(std::is_trivially_copyable_v<SamplerState> && sizeof(SamplerState)==13*sizeof(uint32_t));
    bool Find(const std::array<SamplerState,4>& samplers,
              const std::array<uint32_t,4>& levels,uint32_t shadows,
              bool clamp,uint32_t anisotropy,uint32_t& slot)const noexcept {
        if(!valid_||shadows!=shadows_||clamp!=clamp_||anisotropy!=anisotropy_||
           levels!=levels_||std::memcmp(samplers.data(),samplers_.data(),sizeof(samplers_)))return false;
        slot=slot_;return true;
    }
    void Remember(const std::array<SamplerState,4>& samplers,
                  const std::array<uint32_t,4>& levels,uint32_t shadows,
                  bool clamp,uint32_t anisotropy,uint32_t slot)noexcept {
        std::memcpy(samplers_.data(),samplers.data(),sizeof(samplers_));
        levels_=levels;shadows_=shadows;clamp_=clamp;anisotropy_=anisotropy;slot_=slot;valid_=true;
    }
    // Must accompany every descriptor-heap replacement, including blit rollover.
    // The frame's existing fence-owned heap references retain pending GPU work.
    void Invalidate()noexcept{valid_=false;}
};
} // namespace gpu
