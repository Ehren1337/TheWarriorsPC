#pragma once

#include "indexed_packer_binding.h"

#include <algorithm>
#include <array>

namespace temp_recomp {

// The decoder supplies these fields for a proved continuation. The original
// tail emits one strip per adjacent column, two 16-bit indices per row,
// two 32-bit strip table entries, one flag byte and three float words.
struct IndexedPackerContinuationLayout {
    uint32_t strip_cursor, index_cursor, strip_sizes, strip_offsets;
    uint32_t strip_flags, strip_vectors, index_data;
    uint32_t strip_limit, index_limit, private_stack_bytes;
    std::span<const IndexedGuestRange> uniforms;
};

struct IndexedPackerContinuation {
    IndexedGuestRange indices;
    uint32_t strip_count;
};

// Called under stable mappings and exclusive access. This only checks the
// retained effects; floating point and the skipping recipe need their own
// guards. A refused continuation must execute the complete original call.
inline std::optional<IndexedPackerContinuation> InspectIndexedPackerContinuation(
    const mem::BackingLease& lease, const IndexedPackerCall& call, const IndexedPackerBindingRecipe& recipe,
    const IndexedPackerContinuationLayout& layout, uint32_t call_stack, uint32_t fs_base) {
    if (call.columns < 2 || !call.rows || !layout.private_stack_bytes || layout.uniforms.empty() ||
        uint64_t(call.columns) * call.rows != call.append.vertex_count ||
        call_stack <= layout.private_stack_bytes || recipe.entry.call_esp_displacement >= 0 ||
        !call.output.CanPublish(lease)) return {};

    const auto mapping = lease.MappingToken();
    if (!mapping || uint64_t(call.bank.record) + recipe.bank.record_stride > (uint64_t(1) << 32) ||
        !IsIndexedBankRange(lease, call.bank.record, recipe.bank.record_stride)) return {};
    const auto member = [&](uint32_t offset) -> std::optional<uint32_t> {
        if ((offset & 3) || uint64_t(offset) + 4 > recipe.bank.record_stride) return {};
        uint32_t value;
        std::memcpy(&value, mapping.base + call.bank.record + offset, sizeof(value));
        return value;
    };
    const auto strip = member(layout.strip_cursor), index = member(layout.index_cursor);
    if (!strip || !index) return {};
    const uint32_t strips = call.columns - 1;
    const uint64_t indices = uint64_t(strips) * call.rows * 2;
    if (uint64_t(*strip) + strips > layout.strip_limit ||
        uint64_t(*index) + indices > layout.index_limit) return {};

    const auto span = [&](uint64_t address, uint64_t bytes, auto valid) -> std::optional<IndexedGuestRange> {
        if (address > UINT32_MAX || !bytes || bytes > UINT32_MAX || address + bytes > (uint64_t(1) << 32))
            return {};
        const IndexedGuestRange range{uint32_t(address), uint32_t(bytes)};
        return valid(lease, range.address, range.bytes) ? std::optional{range} : std::nullopt;
    };
    const auto ordinary = [&](uint64_t address, uint64_t bytes) {
        return span(address, bytes, IsOrdinaryPackerRange);
    };
    const auto bank = [&](uint64_t address, uint64_t bytes) {
        return span(address, bytes, IsIndexedBankRange);
    };
    const auto array = [&](uint32_t field, uint32_t first, uint64_t count,
                           uint32_t stride) -> std::optional<IndexedGuestRange> {
        const auto pointer = member(field);
        if (!pointer || !*pointer || *pointer % std::min(stride, 4u)) return {};
        return bank(uint64_t(*pointer) + uint64_t(first) * stride, count * stride);
    };
    // Only validated ranges reach this comparison. A physical range lies
    // wholly in one view and has a live allocation under the backing lease.
    const auto canonicalize = [](IndexedGuestRange range) {
        if (range.address >= mem::kWriteCombineBase &&
            range.address - mem::kWriteCombineBase < mem::kPhysicalSize)
            range.address = mem::kContiguousBase + (range.address - mem::kWriteCombineBase);
        return range;
    };
    const auto overlap = [](IndexedGuestRange a, IndexedGuestRange b) {
        return a.address < uint64_t(b.address) + b.bytes && b.address < uint64_t(a.address) + a.bytes;
    };
    const int64_t holder_slot = int64_t(call_stack) - recipe.entry.call_esp_displacement + recipe.entry.holder_slot;
    if (holder_slot <= 0 || (holder_slot & 3) || !ordinary(uint64_t(holder_slot), 4)) return {};
    uint32_t holder;
    std::memcpy(&holder, mapping.base + holder_slot, sizeof(holder));
    if (!holder) return {};

    const auto frame_bytes = uint64_t(layout.private_stack_bytes) +
                             uint64_t(-int64_t(recipe.entry.call_esp_displacement)) + 16;
    const std::array ranges{
        ordinary(call.source, uint64_t(call.columns) * recipe.entry.source_record_stride),
        ordinary(call_stack - layout.private_stack_bytes, frame_bytes),
        ordinary(fs_base, 4),
        bank(call.bank.record, recipe.bank.record_stride),
        bank(uint64_t(holder) + recipe.bank.owner_field, 4),
        bank(uint64_t(call.bank.object) + recipe.bank.selector_field, 4),
        bank(uint64_t(call.bank.resource) + recipe.bank.resource_data_field, 4),
        bank(call.bank.data, uint64_t(call.packed_prefix_bytes) + call.append.bytes),
        array(layout.strip_sizes, *strip, strips, 4),
        array(layout.strip_offsets, *strip, strips, 4),
        array(layout.strip_flags, *strip, strips, 1),
        array(layout.strip_vectors, *strip, strips, 12),
        array(layout.index_data, *index, indices, 2),
    };
    for (const auto uniform : layout.uniforms)
        if (!ordinary(uniform.address, uniform.bytes)) return {};
    std::array<IndexedGuestRange, ranges.size()> canonical{};
    for (size_t i = 0; i < ranges.size(); ++i) {
        if (!ranges[i]) return {};
        canonical[i] = canonicalize(*ranges[i]);
        for (size_t j = 0; j < i; ++j)
            if (overlap(canonical[i], canonical[j])) return {};
        for (const auto uniform : layout.uniforms)
            if (overlap(canonical[i], uniform)) return {};
    }
    return IndexedPackerContinuation{*ranges.back(), strips};
}

} // namespace temp_recomp
