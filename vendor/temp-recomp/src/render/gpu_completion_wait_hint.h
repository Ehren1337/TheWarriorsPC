// Refresh scheduling adapted from the bundled runtime/gpu/completion_wait_hint.h.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>

namespace gpu {

class CompletionWaitHint {
    std::atomic<bool> pending_{false};

public:
    void Arm() noexcept { pending_.store(true, std::memory_order_release); }
    bool Pending() const noexcept { return pending_.load(std::memory_order_acquire); }
    void Clear() noexcept { pending_.store(false, std::memory_order_release); }

    bool TakeIfPending(uint64_t completed, uint64_t target) noexcept {
        constexpr auto removed = std::numeric_limits<uint64_t>::max();
        if (completed == removed || target == removed || completed >= target) return false;
        return pending_.exchange(false, std::memory_order_acq_rel);
    }
};

inline CompletionWaitHint refresh_completion_wait_hint;

} // namespace gpu

namespace temp_recomp {

using gpu::CompletionWaitHint;

struct GpuCompletionWaitSelection {
    uint32_t probe_ms;
    bool used_refresh_hint;
};

// Fixed developer settings leave the hint untouched. When no hint is armed,
// the completion reader is skipped. Only one still-pending wait can consume it.
template<class ReadCompletion>
GpuCompletionWaitSelection SelectGpuCompletionWait(
    CompletionWaitHint& hint, std::optional<uint32_t> fixed_probe_ms,
    uint64_t target, ReadCompletion read_completed) {
    const bool use_hint = !fixed_probe_ms && hint.Pending() &&
                          hint.TakeIfPending(read_completed(), target);
    return {use_hint ? 1u : fixed_probe_ms.value_or(0), use_hint};
}

} // namespace temp_recomp
