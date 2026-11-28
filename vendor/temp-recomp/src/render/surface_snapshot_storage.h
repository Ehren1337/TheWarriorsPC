#pragma once

#include "surface_rows.h"

namespace temp_recomp {

// A late copy supersedes the synchronously read pixels. Keep one allocation
// for the next synchronous snapshot instead of one per target.
class SurfaceSnapshotStorage {
private:
    std::vector<uint8_t> spare_;

public:
    void Discard(std::vector<uint8_t>& snapshot) noexcept {
        if (!snapshot.capacity()) return;
        spare_.swap(snapshot);
        std::vector<uint8_t>{}.swap(snapshot);
    }

    bool Pack(std::vector<uint8_t>& snapshot, uint32_t width, uint32_t height,
              std::span<const uint8_t> rows, uint32_t pitch) {
        const uint64_t row = uint64_t(width) * 4;
        if (row > pitch) return false;
        const uint64_t bytes = row * height;
        if (bytes <= snapshot.capacity() || bytes > spare_.capacity())
            return PackSurfaceRows(snapshot, width, height, rows, pitch);

        // Pack validates the rows and overwrites every byte. Keeping the
        // spare's old size avoids zeroing it before an equal-size copy.
        if (!PackSurfaceRows(spare_, width, height, rows, pitch)) return false;
        snapshot.swap(spare_);
        return true;
    }
};

} // namespace temp_recomp
