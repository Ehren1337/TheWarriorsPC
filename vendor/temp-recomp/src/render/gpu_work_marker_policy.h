#pragma once

#include <stdexcept>
#include <string_view>

namespace temp_recomp {

enum class GpuWorkMarkerMode { Automatic, Ordered, Queued };

inline GpuWorkMarkerMode ParseGpuWorkMarkerMode(const char* value) {
    if (!value) return GpuWorkMarkerMode::Automatic;
    const std::string_view setting(value);
    if (setting == "0") return GpuWorkMarkerMode::Ordered;
    if (setting == "1") return GpuWorkMarkerMode::Queued;
    throw std::invalid_argument("TEMP_RECOMP_QUEUED_GPU_WORK_MARKERS must be0or1");
}

// The producer selects one marker namespace for the life of the queue.
class GpuWorkMarkerPolicy {
public:
    void SelectSourcePresentation(bool eligible) noexcept {
        if (!started_ && eligible) source_presentation_ = true;
    }

    bool UsesQueued(GpuWorkMarkerMode mode) const noexcept {
        return mode == GpuWorkMarkerMode::Queued ||
               (mode == GpuWorkMarkerMode::Automatic && source_presentation_);
    }

    void Begin() noexcept { started_ = true; }

private:
    bool source_presentation_ = false;
    bool started_ = false;
};

} // namespace temp_recomp
