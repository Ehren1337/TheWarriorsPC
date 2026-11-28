#pragma once

#include <cstdint>

namespace temp_recomp {

// An owned native texture that can outlive its renderer generation. Its
// backend verifies the live allocation and device before binding it again.
class RetainedRenderTarget {
public:
    virtual ~RetainedRenderTarget() = default;
    virtual bool HasNewerGpuContents() const noexcept = 0;
};

} // namespace temp_recomp
