#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace temp_recomp {

class GeometryRecord;
class D3D12GeometryCompute;

// The renderer owns command ordering, upload storage and fence retirement.
// Compute requires a proved kernel extent. A copy takes one fully packed
// layout with exactly the reserved output size.
struct OrderedGeometryDispatch {
    std::shared_ptr<const D3D12GeometryCompute> kernel;
    size_t input_bytes;
    std::array<uint32_t,8> constants;
    uint32_t groups;
    bool copy = false;

    static OrderedGeometryDispatch Copy(size_t bytes) noexcept {
        return {{}, bytes, {}, 0, true};
    }
};

class OrderedGeometryReservation {
public:
    virtual ~OrderedGeometryReservation() = default;
    // A successful seal transfers the reservation once. The caller supplies
    // immutable bytes and retains the CPU fallback until draw publication.
    virtual std::shared_ptr<const GeometryRecord> Seal(
        std::shared_ptr<const std::vector<uint8_t>> input) = 0;
};

} // namespace temp_recomp
