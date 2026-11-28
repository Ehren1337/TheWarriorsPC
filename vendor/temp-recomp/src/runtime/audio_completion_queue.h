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
// Completion ownership adapted from the bundled DirectSound runtime.
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace temp_recomp {

struct AudioCompletion {
    uint32_t voice, callback, context, packet_context, status;
    friend bool operator==(const AudioCompletion&, const AudioCompletion&) = default;
};

// The caller serializes queue changes and runs drained callbacks after
// releasing its lock. Each batch and the pending queue retain FIFO order.
class AudioCompletionQueue {
public:
    using Batch = std::vector<AudioCompletion>;

    bool empty() const noexcept { return pending_.empty(); }
    std::span<const AudioCompletion> Pending() const noexcept { return pending_; }

    // Notify a waiting consumer only on the empty-to-nonempty transition.
    bool Push(AudioCompletion completion) {
        const bool wake = pending_.empty();
        pending_.push_back(completion);
        return wake;
    }

    Batch Take() noexcept {
        return std::exchange(pending_, Batch{});
    }

    void TakeVoice(uint32_t voice, Batch& destination) {
        const auto matches = [voice](const AudioCompletion& entry) { return entry.voice == voice; };
        const auto count = static_cast<Batch::size_type>(std::count_if(pending_.begin(), pending_.end(), matches));
        if (!count) return;
        if (count == pending_.size() && destination.empty()) {
            destination = Take();
            return;
        }

        // Reserve before removing entries so allocation failure leaves the
        // pending order intact. Compact surviving entries in their old order.
        if (count > destination.max_size() - destination.size())
            throw std::length_error("Native audio callback batch exceeds capacity");
        destination.reserve(destination.size() + count);
        auto survivor = pending_.begin();
        for (const auto& entry : pending_) {
            if (matches(entry))
                destination.push_back(entry);
            else
                *survivor++ = entry;
        }
        if (survivor == pending_.begin())
            pending_ = Batch{};
        else
            pending_.erase(survivor, pending_.end());
    }

private:
    Batch pending_;
};

}  // namespace temp_recomp
