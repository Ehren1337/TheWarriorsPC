#pragma once

#include <cstdint>
#include <span>

namespace temp_recomp {

// The compiler emits these arrays in the executable's read-only data.
template<class Function>
struct GeneratedFunctionMap {
    struct ResumeStack {
        uint32_t guest;
        int32_t offset;
    };

    std::span<const uint32_t> addresses;
    std::span<const Function> functions;
    std::span<const ResumeStack> resume_stacks;
};

} // namespace temp_recomp
