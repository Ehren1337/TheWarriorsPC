#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>

namespace temp_recomp {

// The queue producer charges each shared allocation through its latest batch.
// This ledger borrows identity through weak keys and owns no live payloads.
class QueuedGeometryRetirement {
public:
    struct Dependency {
        std::size_t bytes;
        uint64_t last_batch;
    };
    using Dependencies = std::map<std::weak_ptr<const void>, Dependency, std::owner_less<void>>;

    uint64_t ObservedBatch() const noexcept { return observed_batch_; }

    // Both arguments describe the same worker completion watermark, sampled
    // after the worker releases that batch's geometry records. The private
    // counter is cumulative, with unsigned subtraction handling wraparound.
    std::size_t Reclaim(uint64_t completed, std::size_t private_total, Dependencies& dependencies) noexcept {
        if (completed <= observed_batch_) return 0;
        observed_batch_ = completed;
        std::size_t released = private_total - observed_private_;
        observed_private_ = private_total;
        for (auto it = dependencies.begin(); it != dependencies.end();) {
            if (it->second.last_batch > completed) {
                ++it;
                continue;
            }
            released += it->second.bytes;
            it = dependencies.erase(it);
        }
        return released;
    }

private:
    uint64_t observed_batch_ = 0;
    std::size_t observed_private_ = 0;
};

} // namespace temp_recomp
