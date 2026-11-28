#pragma once

#include "../runtime/indexed_packer_packet.h"
#include "ordered_geometry_reservation.h"

#include <utility>

namespace temp_recomp {

struct IndexedPackerBindingRecipe;

// Run outside the guest backing lease, before publishing deferred output.
// If the planner, arena, or seal declines, the caller still owns the
// ordinary producer path. The GPU and guest materializer share one packet.
template<class Backend, class Layout>
std::shared_ptr<const GeometryRecord> TrySealIndexedPackerGeometry(
    Backend& backend, const IndexedPackerBindingRecipe& recipe, const Layout& layout,
    const IndexedPackerPacket& packet) {
    auto payload = packet.Packet();
    if (!payload || packet.IndexCount() != layout.Shape().index_count) return {};

    OrderedGeometryDispatch dispatch{};
    if (!backend.PlanCertifiedIndexedGeometry(recipe, layout, packet.GpuInput(), dispatch) ||
        dispatch.copy || !dispatch.kernel || dispatch.input_bytes != payload->size() ||
        dispatch.constants[2] != packet.IndexSource() || dispatch.constants[5] != packet.PrefixSource())
        return {};

    auto reservation = backend.ReserveOrderedGeometry(layout, dispatch);
    return reservation ? reservation->Seal(std::move(payload)) : nullptr;
}

// Bind the exact producer packet and backend to a successful native seal.
// The renderer's queue charge may own a work item rather than the input bytes.
class SealedIndexedPackerGeometry {
public:
    template<class Backend, class Layout>
    static std::optional<SealedIndexedPackerGeometry> Seal(Backend& backend,
        const IndexedPackerBindingRecipe& recipe,const Layout& layout,const IndexedPackerPacket& packet) {
        auto record=TrySealIndexedPackerGeometry(backend,recipe,layout,packet);
        if(!record)return {};
        return SealedIndexedPackerGeometry(&backend,packet.Packet(),std::move(record));
    }
    bool Matches(const void* backend,const IndexedPackerPacket& source) const noexcept {
        return backend_==backend && packet_ && packet_==source.Packet();
    }
    const std::shared_ptr<const GeometryRecord>& Record() const noexcept { return record_; }
private:
    SealedIndexedPackerGeometry(const void* backend,std::shared_ptr<const std::vector<uint8_t>> packet,
                                std::shared_ptr<const GeometryRecord> record) :
        backend_(backend),packet_(std::move(packet)),record_(std::move(record)) {}
    const void* backend_;
    std::shared_ptr<const std::vector<uint8_t>> packet_;
    std::shared_ptr<const GeometryRecord> record_;
};

} // namespace temp_recomp
