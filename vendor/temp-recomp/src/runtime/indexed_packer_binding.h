#pragma once

#include "indexed_bank_binding.h"
#include "indexed_output_observer.h"

#include <cstring>
#include <span>

namespace temp_recomp {

enum class IndexedPackerBase { EntryStack, Fs };

struct IndexedPackerReturnAccess {
    IndexedPackerBase base;
    int32_t displacement;
    uint32_t bytes;
};

struct IndexedPackerEntryLayout {
    uint32_t object_register, column_slot, row_slot, source_slot;
    uint32_t source_address, source_row_stride, source_record_stride;
    int32_t call_esp_displacement;
    uint32_t holder_slot;
    std::span<const IndexedPackerReturnAccess> return_accesses;
};

struct IndexedPackerBindingRecipe {
    uint32_t producer, call_site, callee, resume, callee_pop;
    IndexedBankLayout bank;
    IndexedPackerEntryLayout entry;
};

struct IndexedPackerInputBounds {
    uint32_t columns, rows, source_bytes;
};

struct IndexedPackerCall {
    IndexedBankBinding bank;
    IndexedBankAppend append;
    uint32_t columns, rows, source, source_bytes, packed_prefix_bytes;
    IndexedOutputObserver output;
};

inline bool IsOrdinaryPackerRange(const mem::BackingLease& lease, uint32_t address, uint32_t bytes) {
    const uint64_t end = uint64_t(address) + bytes;
    const auto avoids = [&](uint32_t window) {
        return end <= window || address >= uint64_t(window) + mem::kPhysicalSize;
    };
    return address && avoids(mem::kContiguousBase) && avoids(mem::kWriteCombineBase) &&
           lease.Contains(address, bytes);
}

// Both execution gates must be held. The backing lease also keeps a live
// physical allocation from being freed while its bank metadata is accessed.
inline bool IsIndexedBankRange(const mem::BackingLease& lease, uint32_t address, uint32_t bytes) {
    return IsOrdinaryPackerRange(lease, address, bytes) ||
           bool(lease.ObservePhysicalAllocation(address, bytes));
}

// Inspect the live, pre-push registers. The caller establishes exclusive
// access to the source values and supplies the independently proved row
// bounds. The lease stabilizes mappings only. This never runs guest code,
// copies source rows, or commits a deferred replacement.
inline std::optional<IndexedPackerCall> InspectIndexedPackerCall(
    const mem::BackingLease& lease, const IndexedBankLayout& bank_layout,
    const IndexedPackerEntryLayout& entry, const IndexedPackerInputBounds& bounds,
    const IndexedBankBinding& acquired, const mem::PhysicalAllocationOwner& acquired_owner,
    std::span<const uint32_t, 8> registers, uint32_t fs_base) {
    const auto mapping = lease.MappingToken();
    const uint32_t call_stack = registers[4];
    if (!mapping || call_stack < 4 || entry.object_register >= registers.size() ||
        !entry.source_row_stride || !entry.source_record_stride ||
        entry.call_esp_displacement >= 0 || entry.return_accesses.empty() ||
        !bounds.columns || !bounds.rows || !bounds.source_bytes || !fs_base) return {};

    const int64_t producer_stack = int64_t(call_stack) - entry.call_esp_displacement;
    const uint32_t packer_stack = call_stack - 4;
    const auto ordinary = [&](int64_t address, uint32_t bytes) {
        return address > 0 && address <= UINT32_MAX &&
               IsOrdinaryPackerRange(lease, uint32_t(address), bytes);
    };
    const auto read = [&](int64_t address) -> std::optional<uint32_t> {
        if ((address & 3) || !ordinary(address, sizeof(uint32_t))) return {};
        uint32_t value;
        std::memcpy(&value, mapping.base + address, sizeof(value));
        return value;
    };
    if (!ordinary(producer_stack, 4) || !ordinary(packer_stack, 4)) return {};
    const auto holder = read(producer_stack + entry.holder_slot);
    const auto columns = read(int64_t(packer_stack) + entry.column_slot);
    const auto rows = read(int64_t(packer_stack) + entry.row_slot);
    const auto source = read(int64_t(packer_stack) + entry.source_slot);
    if (!holder || !columns || !rows || !source || !*columns || *columns > bounds.columns ||
        !*rows || *rows > bounds.rows || *source != entry.source_address) return {};

    const uint64_t row_bytes = uint64_t(*rows) * entry.source_row_stride;
    if (row_bytes > entry.source_record_stride) return {};
    const uint64_t source_bytes = uint64_t(*columns - 1) * entry.source_record_stride + row_bytes;
    if (source_bytes > bounds.source_bytes || !ordinary(*source, uint32_t(source_bytes))) return {};
    const auto touches_source = [&](int64_t begin, uint32_t bytes) {
        return begin < int64_t(*source) + int64_t(source_bytes) &&
               int64_t(*source) < begin + bytes;
    };
    if (touches_source(packer_stack, 4) ||
        touches_source(int64_t(packer_stack) + entry.column_slot, 4) ||
        touches_source(int64_t(packer_stack) + entry.row_slot, 4) ||
        touches_source(int64_t(packer_stack) + entry.source_slot, 4)) return {};
    for (const auto& access : entry.return_accesses) {
        const int64_t base = access.base == IndexedPackerBase::EntryStack ? producer_stack : fs_base;
        const auto address = base + access.displacement;
        if (!ordinary(address, access.bytes) || touches_source(address, access.bytes)) return {};
    }

    const auto bank = ReadIndexedBank(bank_layout, *holder, [&](uint32_t address) {
        if (touches_source(address, 4) || !IsIndexedBankRange(lease, address, 4))
            return std::optional<uint32_t>{};
        uint32_t value;
        std::memcpy(&value, mapping.base + address, sizeof(value));
        return std::optional<uint32_t>{value};
    });
    if (!bank) return {};
    const auto append = CheckIndexedBankAppend(bank_layout, acquired, *bank,
        registers[entry.object_register], *columns, *rows, [&](uint32_t address, uint32_t bytes) {
            return acquired_owner.LiveIdentity(lease, address, bytes) != 0;
        });
    if (!append) return {};
    const uint64_t prefix_bytes = uint64_t(bank->count) * bank_layout.vertex_stride;
    const uint64_t packed_bytes = prefix_bytes + append->bytes;
    if (packed_bytes > UINT32_MAX || !acquired_owner.LiveIdentity(lease, bank->data, uint32_t(packed_bytes)))
        return {};
    auto output = IndexedOutputObserver::Capture(lease, append->address, append->bytes);
    if (!output) return {};
    return IndexedPackerCall{*bank, *append, *columns, *rows, *source, uint32_t(source_bytes),
                             uint32_t(prefix_bytes), std::move(*output)};
}

} // namespace temp_recomp
