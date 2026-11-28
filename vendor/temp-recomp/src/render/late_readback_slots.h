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
// The slot selection from the bundled D3D12 backend keeps its existing terms.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace temp_recomp {

template<std::size_t N>
constexpr int NewestLateReadbackSlot(std::span<const uint64_t, N> fences,
                                     std::span<const uint64_t, N> frames,
                                     uint64_t completed, uint64_t now) noexcept {
    if (completed == UINT64_MAX) return -1; // Direct3D reports a removed device.
    int best = -1;
    for (std::size_t i = 0; i < N; ++i) {
        const auto fence = fences[i];
        if (fence && fence <= completed && now - frames[i] <= N + 1 &&
            (best < 0 || fence > fences[best])) {
            best = static_cast<int>(i);
        }
    }
    return best;
}

// Expiry and real completion are independent. Keep the whole ring while
// any published slot can still publish pixels, or any GPU copy is pending.
template<std::size_t N>
constexpr bool CanRetireLateReadbackSlots(std::span<const uint64_t, N> fences,
                                         std::span<const uint64_t, N> frames,
                                         uint64_t completed, uint64_t now) noexcept {
    if (completed == UINT64_MAX) return false;
    for (std::size_t i = 0; i < N; ++i) {
        if (!fences[i]) continue;
        if (fences[i] > completed || frames[i] > now || now - frames[i] <= N + 1)
            return false;
    }
    return true;
}

// The caller holds the late-readback lock. Once the guest holds a snapshot,
// its slot still participates in age/availability checks, but its buffer can
// back a new write. An unconsumed snapshot or a pending GPU copy keeps its buffer.
template<class Resource, std::size_t N>
constexpr void ReuseDeliveredLateReadbackBuffer(Resource (&buffers)[N], const uint64_t (&fences)[N],
                                                std::size_t destination, uint64_t completed, uint64_t delivered) noexcept {
    if (buffers[destination] || !delivered || completed == UINT64_MAX) return;
    for (std::size_t i = 0; i < N; ++i) {
        const uint64_t fence = fences[i];
        if (buffers[i] && fence && fence <= delivered && fence <= completed) {
            buffers[destination] = std::move(buffers[i]);
            return;
        }
    }
}

} // namespace temp_recomp
