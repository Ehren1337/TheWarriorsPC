#pragma once

#include "indexed_packer_binding.h"
#include "indexed_packer_packet.h"

namespace temp_recomp {

// Adapter for checked guest memory. The lease stabilizes mappings. The
// caller also holds guest and host write exclusions during capture.
class IndexedPackerSnapshot : public IndexedPackerPacket {
public:
    static std::optional<IndexedPackerSnapshot> Capture(
        const mem::BackingLease& lease, const IndexedPackerCall& call,
        const IndexedPackerEntryLayout& entry, IndexedPackerRows layout,
        uint32_t coefficient_address, uint32_t rounding, uint32_t index_count,
        uint32_t maximum_packet_bytes) {
        if (layout.source_stride != entry.source_row_stride ||
            uint64_t(call.columns) * call.rows != call.append.vertex_count ||
            uint64_t(call.append.vertex_count) * layout.packed_stride != call.append.bytes ||
            !call.output.CanPublish(lease) ||
            !IsOrdinaryPackerRange(lease, call.source, call.source_bytes) ||
            !IsOrdinaryPackerRange(lease, coefficient_address, 4)) return {};

        const uint64_t total_output = uint64_t(call.packed_prefix_bytes) + call.append.bytes;
        if (total_output > UINT32_MAX ||
            uint64_t(call.bank.data) + call.packed_prefix_bytes != call.append.address ||
            !lease.PhysicalMappingToken(call.bank.data, uint32_t(total_output))) return {};

        const auto mapping = lease.MappingToken();
        if (!mapping) return {};
        const auto coefficient = indexed_packer_detail::LoadWord(mapping.base + coefficient_address);
        auto packet = Build(layout, call.columns, call.rows, call.append.first_vertex,
            {mapping.base + call.source, call.source_bytes}, entry.source_record_stride,
            {mapping.base + call.bank.data, call.packed_prefix_bytes},
            coefficient, rounding, index_count, maximum_packet_bytes);
        if (!packet) return {};
        return IndexedPackerSnapshot(std::move(*packet));
    }

private:
    explicit IndexedPackerSnapshot(IndexedPackerPacket&& packet)
        : IndexedPackerPacket(std::move(packet)) {}
};

} // namespace temp_recomp
