#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace temp_recomp {

struct ImageCommitRun {
    uintptr_t start;
    size_t bytes;
};

struct ImageCommitRegion {
    size_t bytes = 0;
    bool committed = false;
};

// The owner serializes host transitions. Each reported region must fit in
// the request. Each reserved region must support one atomic commit and undo.
// Discover the entire request before any host operation changes its state.
template<class Query, class Commit, class Undo>
bool CommitImageRuns(uintptr_t start, size_t bytes, size_t page_size,
                     Query&& query, Commit&& commit, Undo&& undo) {
    if (!page_size || start % page_size || bytes % page_size ||
        bytes > std::numeric_limits<uintptr_t>::max() - start)
        return false;

    std::vector<ImageCommitRun> pending;
    while (bytes) {
        const auto region = query(start, bytes);
        if (!region.bytes || region.bytes > bytes || region.bytes % page_size)
            return false;
        if (!region.committed)
            pending.push_back({start, region.bytes});
        start += region.bytes;
        bytes -= region.bytes;
    }

    for (size_t index = 0; index < pending.size(); ++index) {
        if (commit(pending[index])) continue;
        while (index) {
            if (!undo(pending[--index]))
                throw std::runtime_error("Restore reserved image pages after commit failure");
        }
        return false;
    }
    return true;
}

} // namespace temp_recomp
