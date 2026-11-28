// Timer ownership carried forward from the modified XboxXBERecomp
// runtime/kernel/objects.cpp.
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

#include "kernel_object.h"

#include <cassert>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>

namespace temp_recomp {

// Externally synchronized. Each active timer owns one action and one deadline
// node, with a non-owning index for direct cancellation. Return retired
// actions so the caller can release guest resources outside the timer lock.
template<class Thread>
class KernelTimerQueue {
public:
    struct Action {
        kernel::ObjectRef timer;
        int32_t period_ms = 0;
        uint32_t dpc = 0;
        std::weak_ptr<Thread> apc_thread;
        uint32_t apc_routine = 0;
        uint32_t apc_context = 0;
        int64_t absolute_due = -1;
    };

    KernelTimerQueue() = default;
    KernelTimerQueue(const KernelTimerQueue&) = delete;
    KernelTimerQueue& operator=(const KernelTimerQueue&) = delete;

    std::optional<int64_t> NextDeadline() const noexcept {
        if (schedule_.empty()) return std::nullopt;
        return schedule_.begin()->first;
    }

    const Action& First() const noexcept {
        assert(!schedule_.empty());
        return schedule_.begin()->second;
    }

    std::optional<Action> Schedule(int64_t deadline, Action&& action) {
        assert(action.timer);
        const auto [found, inserted] = active_.try_emplace(action.timer.get(), schedule_.end());
        if (inserted) {
            // Reserve both nodes before moving ownership out of the caller.
            try {
                found->second = schedule_.emplace(deadline, Action{});
            } catch (...) {
                active_.erase(found);
                throw;
            }
            found->second->second = std::move(action);
            return std::nullopt;
        }

        auto node = schedule_.extract(found->second);
        auto retired = std::exchange(node.mapped(), std::move(action));
        node.key() = deadline;
        found->second = schedule_.insert(std::move(node));
        return retired;
    }

    std::optional<Action> Cancel(const kernel::Object& timer) {
        const auto found = active_.find(&timer);
        if (found == active_.end()) return std::nullopt;
        auto retired = std::move(found->second->second);
        schedule_.erase(found->second);
        active_.erase(found);
        return retired;
    }

    Action PopFirst() {
        assert(!schedule_.empty());
        const auto first = schedule_.begin();
        active_.erase(first->second.timer.get());
        auto retired = std::move(first->second);
        schedule_.erase(first);
        return retired;
    }

    template<class ConvertDeadline>
    void RescheduleAbsolute(const ConvertDeadline& convert) {
        // Detach before reinserting so an entry is visited once even if its new
        // deadline sorts after the remaining entries. Reuse the existing nodes.
        ScheduleMap absolute;
        for (auto it = schedule_.begin(); it != schedule_.end();) {
            const auto entry = it++;
            if (entry->second.absolute_due >= 0) absolute.insert(schedule_.extract(entry));
        }
        while (!absolute.empty()) {
            auto node = absolute.extract(absolute.begin());
            const auto found = active_.find(node.mapped().timer.get());
            node.key() = convert(node.mapped().absolute_due);
            found->second = schedule_.insert(std::move(node));
        }
    }

    // Periodic timers advance from the last scheduled deadline. This preserves
    // catch-up and avoids drifting with the host's callback scheduling delay.
    void AdvanceFirst() {
        assert(!schedule_.empty() && First().period_ms > 0);
        auto node = schedule_.extract(schedule_.begin());
        auto found = active_.find(node.mapped().timer.get());
        node.mapped().absolute_due = -1;
        const int64_t interval = int64_t(node.mapped().period_ms) * 1'000'000;
        auto& deadline = node.key();
        deadline = deadline > INT64_MAX - interval ? INT64_MAX : deadline + interval;
        found->second = schedule_.insert(std::move(node));
    }

private:
    // Equivalent deadlines keep insertion order. Rearms and periodic advances
    // join the tail of their new deadline without allocating a new node.
    using ScheduleMap = std::multimap<int64_t, Action>;
    ScheduleMap schedule_;
    std::unordered_map<const kernel::Object*, typename ScheduleMap::iterator> active_;
};

} // namespace temp_recomp
