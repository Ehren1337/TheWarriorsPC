#pragma once

#include <stdexcept>
#include <string_view>

namespace temp_recomp {

enum class VisibilitySubmissionPolicy {
    Immediate,
    OnDemand,
    PublishedWorkMarker,
};

constexpr bool VisibilityDefersAtWorkMarker(const char* value) noexcept {
    return value && std::string_view(value) == "auto";
}

inline VisibilitySubmissionPolicy ParseVisibilitySubmissionPolicy(const char* value) {
    const std::string_view option = value ? value : "0";
    if (option == "0") return VisibilitySubmissionPolicy::Immediate;
    if (option == "1") return VisibilitySubmissionPolicy::OnDemand;
    if (VisibilityDefersAtWorkMarker(value)) return VisibilitySubmissionPolicy::PublishedWorkMarker;
    throw std::invalid_argument("TEMP_RECOMP_DEFER_VISIBILITY_SUBMIT must be 0, 1 or auto");
}

constexpr bool DeferVisibilitySubmission(VisibilitySubmissionPolicy policy,
                                         bool published_work_marker) noexcept {
    return policy == VisibilitySubmissionPolicy::OnDemand ||
           (policy == VisibilitySubmissionPolicy::PublishedWorkMarker && published_work_marker);
}

} // namespace temp_recomp
