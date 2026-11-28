#pragma once

#include <cstdint>
#include <optional>

namespace temp_recomp {

// Emitted from the decoded producer's addressing recipe. These numeric fields
// describe the bank. They do not prove who can modify or observe its storage.
struct IndexedBankLayout {
    uint32_t owner_field, selector_field, first_record, record_stride;
    uint32_t data_field, count_field, resource_data_field, alias_mask;
    uint32_t vertex_stride, vertex_capacity;
};

struct IndexedBankBinding {
    uint32_t object, selector, record, resource, data, count;
    bool SameStorage(const IndexedBankBinding& other) const noexcept {
        return object==other.object && selector==other.selector && record==other.record &&
            resource==other.resource && data==other.data;
    }
};

struct IndexedBankAppend {
    uint32_t first_vertex, vertex_count, address, bytes;
};

// The caller holds the real backing lease. A mapped read must return no word
// for an invalid address. The original resource acquire has already run.
template<class Read>
std::optional<IndexedBankBinding> ReadIndexedBank(const IndexedBankLayout& layout,
                                                 uint32_t holder,Read&& read) {
    const auto load=[&](uint64_t address)->std::optional<uint32_t> {
        if ((address&3u) || address>UINT32_MAX-3u) return {};
        return read(uint32_t(address));
    };
    if (!holder || !layout.record_stride || !layout.vertex_stride || !layout.vertex_capacity || !layout.alias_mask) return {};
    const auto object=load(uint64_t(holder)+layout.owner_field);
    if (!object || !*object) return {};
    const auto bank=load(uint64_t(*object)+layout.selector_field);
    if (!bank || *bank>1) return {};
    const uint64_t record=uint64_t(*object)+layout.first_record+uint64_t(*bank)*layout.record_stride;
    const auto resource=load(record);
    const auto data=load(record+layout.data_field);
    const auto count=load(record+layout.count_field);
    if (!resource || !*resource || !data || !*data || !count || *count>layout.vertex_capacity) return {};
    const auto original=load(uint64_t(*resource)+layout.resource_data_field);
    if (!original || *data!=(*original|layout.alias_mask)) return {};
    return IndexedBankBinding{*object,*bank,uint32_t(record),*resource,*data,*count};
}

// Recheck the actual packer's implicit object and current counters. Check the
// complete write extent against the caller's physical allocation ownership.
template<class Contains>
std::optional<IndexedBankAppend> CheckIndexedBankAppend(const IndexedBankLayout& layout,
    const IndexedBankBinding& locked,const IndexedBankBinding& current,uint32_t packer_object,
    uint32_t columns,uint32_t rows,Contains&& contains) {
    if (!locked.SameStorage(current) || packer_object!=current.object || !columns || !rows ||
        current.count<locked.count || current.count>layout.vertex_capacity || !layout.vertex_stride) return {};
    const uint64_t count=uint64_t(columns)*rows;
    if (count>layout.vertex_capacity-current.count) return {};
    const uint64_t address=uint64_t(current.data)+uint64_t(current.count)*layout.vertex_stride;
    const uint64_t bytes=count*layout.vertex_stride;
    if (address>UINT32_MAX || bytes>UINT32_MAX || bytes>(uint64_t(1)<<32)-address ||
        !contains(uint32_t(address),uint32_t(bytes))) return {};
    return IndexedBankAppend{current.count,uint32_t(count),uint32_t(address),uint32_t(bytes)};
}

} // namespace temp_recomp
