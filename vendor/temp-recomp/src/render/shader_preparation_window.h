#pragma once
#include <cstdint>

namespace temp_recomp {

// Observe actual compilation notices on the producer side. Unrelated command
// batches do not spend the geometry lookahead budget.
class ShaderPreparationWindow {
public:
    void Reset(uint64_t generation) noexcept {
        generation_ = generation;
        remaining_ = generation > 1 ? kGeometryBatches : 0;
    }

    void AfterSubmission(uint64_t generation, bool had_geometry) noexcept {
        if (generation != generation_)
            Reset(generation);
        else if (had_geometry && remaining_)
            --remaining_;
    }

    bool Enabled() const noexcept { return generation_ != 0; }
    bool Open() const noexcept { return remaining_ != 0; }

    static constexpr unsigned kGeometryBatches = 8;

private:
    uint64_t generation_ = 0;
    unsigned remaining_ = 0;
};

} // namespace temp_recomp
