#pragma once

#include <cstdint>
#include <iterator>
#include <map>

namespace temp_recomp {

// A transition overrides the initial protection until the next transition.
// Unmodified mappings need no separately allocated metadata.
class GuestProtectionRuns {
public:
    struct Run {
        uint32_t end;
        uint32_t protection;
    };

    Run Query(uint32_t start, uint32_t end, uint32_t initial) const noexcept {
        const auto next = changes_.upper_bound(start);
        return {next == changes_.end() || next->first > end ? end : next->first,
                next == changes_.begin() ? initial : std::prev(next)->second};
    }

    void Set(uint32_t first, uint32_t end, uint32_t pages, uint32_t protection, uint32_t initial) {
        const uint32_t after = Query(end, pages, initial).protection;
        const auto start = changes_.lower_bound(first);
        const uint32_t before = start == changes_.begin() ? initial : std::prev(start)->second;
        changes_.erase(start, changes_.upper_bound(end));
        if (protection != before) changes_.emplace(first, protection);
        if (end < pages && protection != after) changes_.emplace(end, after);
    }

    bool Empty() const noexcept { return changes_.empty(); }

private:
    std::map<uint32_t, uint32_t> changes_;
};

}  // namespace temp_recomp
