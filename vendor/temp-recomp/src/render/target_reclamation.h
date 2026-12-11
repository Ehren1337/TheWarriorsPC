#pragma once

#include "../runtime/physical_reclamation.h"

namespace temp_recomp {

class TargetReclamationSweep {
public:
    template<class Targets, class IsReclaimed, class Retire>
    bool AfterPresent(uint64_t presented, Targets& targets, IsReclaimed reclaimed, Retire retire) {
        constexpr uint64_t sweep_interval = 60;
        const auto epoch = PhysicalReclamationEpoch();
        if (epoch == seen_ && presented % sweep_interval != sweep_interval - 1) return false;
        for (auto target = targets.begin(); target != targets.end();) {
            if (reclaimed(target->second)) retire(target++);
            else ++target;
        }
        // A reclamation during the scan remains visible on the next present.
        // The periodic scan covers a stale mirror added after its epoch passed.
        seen_ = epoch;
        return true;
    }

private:
    uint64_t seen_ = 0;
};

} // namespace temp_recomp
