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
// Carried forward from runtime/xdk/texture_state_3925.h.
#pragma once
#include "../../render/native_graphics_state.h"
#include <cstring>
#if defined(__SSE4_1__)
#include <immintrin.h>
#endif

namespace xdk {
// Compare all three contiguous ranges in their source and native order.
// A mismatch uses the ordinary refresh to preserve expression invalidation
// and mark the exact ranges that changed.
inline bool MatchesTextureStage3925(const uint32_t* native, const uint32_t* source) {
#if defined(__SSE4_1__)
    auto load = [](const uint32_t* p) {
        return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
    };
    auto diff = [&](unsigned n, unsigned s) {
        return _mm_xor_si128(load(native+n),load(source+s));
    };
    // Twelve sampler/alpha words, ten combiner words and ten complex words.
    // Overlap the last two vectors of each ten-word range.
    auto grouped = _mm_or_si128(diff(0,10),diff(4,14));
    grouped = _mm_or_si128(grouped,diff(8,18));
    grouped = _mm_or_si128(grouped,diff(12,0));
    grouped = _mm_or_si128(grouped,diff(16,4));
    grouped = _mm_or_si128(grouped,diff(18,6));
    grouped = _mm_or_si128(grouped,diff(22,22));
    grouped = _mm_or_si128(grouped,diff(26,26));
    grouped = _mm_or_si128(grouped,diff(28,28));
    return _mm_testz_si128(grouped,grouped)!=0;
#else
    return !std::memcmp(native,source+10,48) &&
           !std::memcmp(native+12,source,40) &&
           !std::memcmp(native+22,source+22,40);
#endif
}

// 3925 puts the ten combiner/coordinate states before the twelve sampler
// states. Later libraries put samplers first. Complex states keep their slots.
// Translate the native snapshot only; original CPU tables and getters retain
// their library's layout. The callback preserves ordinary dirty publication.
template<class Refresh>
bool RefreshTextureStage3925(const uint32_t* native, uint32_t source, Refresh&& refresh) {
    static_assert(gpu::kTssAlphaKill == 11 && gpu::kTssColorOp == 12 && gpu::kTssBumpEnvMat00 == 22 && gpu::kTssCount == 32);
    refresh(native, source + 10 * 4, 11 * 4);
    bool expressions_changed = refresh(native + 11, source + 21 * 4, 4);
    expressions_changed |= refresh(native + 12, source, 10 * 4);
    refresh(native + 22, source + 22 * 4, 10 * 4);
    return expressions_changed;
}
} // namespace xdk
