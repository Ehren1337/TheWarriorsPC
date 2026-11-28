#pragma once

#include <cstddef>
#include <cstdint>

namespace gpu {

// Stable cache and program identity used by the existing renderer.
uint64_t Hash(const void* data, size_t size, uint64_t seed = 1469598103934665603ull);
uint64_t HashImageContent(const void* data, size_t size);

} // namespace gpu
