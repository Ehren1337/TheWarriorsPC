#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace temp_recomp {

struct GeometryIndexSpan {
    size_t byte_offset;
    size_t byte_count;
};

// Resolve a nonempty range relative to an immutable 16- or 32-bit index span.
// The same bounds can be used for GPU offsets and CPU capture aliases.
constexpr std::optional<GeometryIndexSpan> SelectGeometryIndexSpan(
    uint32_t available, uint32_t first, uint32_t count, bool index16) noexcept {
    const size_t width = index16 ? 2 : 4;
    if (!count || first > available || count > available - first ||
        available > std::numeric_limits<size_t>::max() / width) return {};
    return GeometryIndexSpan{size_t(first) * width, size_t(count) * width};
}

} // namespace temp_recomp
