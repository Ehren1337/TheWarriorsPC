// Prepare all fence-owned references before returning a CPU descriptor slot.
#pragma once

#include <cstddef>
#include <cstdint>

namespace temp_recomp {

template<class RetainedResources, class FreeViews, class Resource>
void RetireTargetView(RetainedResources& retained, FreeViews& free_views, uint32_t view,
                      const Resource& target, const Resource& feedback) {
    const std::size_t previous = retained.size();
    try {
        retained.push_back(target);
        if (feedback) retained.push_back(feedback);
        free_views.push_back(view);
    } catch (...) {
        while (retained.size() > previous) retained.pop_back();
        throw;
    }
}

} // namespace temp_recomp
