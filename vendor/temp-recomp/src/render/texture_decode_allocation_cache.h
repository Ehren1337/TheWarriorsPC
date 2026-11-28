#pragma once

#include <array>
#include <cstdint>

namespace temp_recomp {
// One renderer device owns this table. The caller uses a fixed pair of native
// texture descriptors that differ only in format and UAV capability.
class TextureDecodeAllocationCache {
public:
    struct Decision {
        bool use_gpu;
        bool valid;
    };

    template<class Query>
    bool UseGpu(uint64_t width, uint32_t height, uint16_t levels, Query&& query) {
        constexpr uint32_t max_dimension = 1u << 14;
        if (!width || width > max_dimension || !height || height > max_dimension || !levels || levels > 15)
            return query().use_gpu;

        const auto shape = (uint32_t(width - 1) << 18) | ((height - 1) << 4) | levels;
        const auto bucket = ((shape ^ (shape >> 15)) * 0x9e3779b9u) >> 27;
        auto& entry = entries_[bucket];
        if ((entry >> 1) == shape) return bool(entry & 1);
        const auto decision = query();
        if (decision.valid) entry = (uint64_t(shape) << 1) | decision.use_gpu;
        return decision.use_gpu;
    }

private:
    std::array<uint64_t, 32> entries_{};
};
}
