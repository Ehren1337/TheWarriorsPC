// Deferred procedure call scheduling carried forward from the modified
// XboxXBERecomp runtime/kernel/objects.cpp.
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
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>

namespace temp_recomp {

// The adapter serializes the queue and the guest KDPC's Inserted flag under
// the same lock. The adapter admits only unqueued DPCs. Work is removed
// before the callback, which may requeue it.
class KernelDpcQueue {
public:
    struct Work {
        uint32_t address;
        uint32_t arg1;
        uint32_t arg2;
    };

    bool Empty() const noexcept { return pending_.empty(); }

    void Push(Work work) { pending_.push_back(work); }

    bool Remove(uint32_t address) {
        const auto item = Find(address);
        if (item == pending_.end()) return false;
        pending_.erase(item);
        return true;
    }

    std::optional<Work> Take() {
        if (pending_.empty()) return std::nullopt;
        const Work work = pending_.front();
        pending_.pop_front();
        return work;
    }

private:
    std::deque<Work>::iterator Find(uint32_t address) {
        return std::find_if(pending_.begin(), pending_.end(), [address](const Work& work) {
            return work.address == address;
        });
    }

    std::deque<Work> pending_;
};

} // namespace temp_recomp
