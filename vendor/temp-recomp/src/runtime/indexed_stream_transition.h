#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace temp_recomp {

// Facts emitted only for a recognized stream/reference implementation.
struct IndexedStreamLayout {
    uint32_t device,resource_slot,stride_slot,slot_size;
    uint32_t dirty_offset,device_stamp_offset,resource_stamp_offset,common_offset,parent_offset;
    uint32_t ref_step,internal_mask,type_mask,recursive_type,release_mask,dirty_same,dirty_changed;
};

struct IndexedStreamTransition {
    uint32_t device_address,device_value,resource_address,resource_value,stride_address,dirty_address;
    uint32_t incoming,incoming_common,old,old_common,old_stamp;
    uint32_t wanted_stride,wanted_dirty,stamp;
};

// This describes the nonrecursive AddRef and no-release paths of the original
// binding. The caller still runs the original, publishes native state in its
// usual order, and validates after the last pending command prefix. Serialize
// metadata access using the actual device contract. Ordinary must rule out
// physical aliases or other non-independent backing for these metadata ranges.
template<class Read,class Ordinary>
std::optional<IndexedStreamTransition> PredictIndexedStreamTransition(const IndexedStreamLayout& layout,
    uint32_t stream,uint32_t incoming,uint32_t stride,Read&& read,Ordinary&& ordinary) {
    if (stream>=16 || !incoming || !stride || !layout.slot_size ||
        !layout.ref_step || !layout.internal_mask || !layout.release_mask) return {};
    struct Span { uint64_t begin, end; };
    std::array<Span,7> spans{};
    unsigned count=0;
    const auto add=[&](uint64_t begin,uint64_t bytes) {
        if (!begin || (begin&3) || !bytes || bytes>UINT32_MAX ||
            begin>UINT32_MAX || bytes>(uint64_t(1)<<32)-begin ||
            !ordinary(uint32_t(begin),uint32_t(bytes))) return false;
        const auto end=begin+bytes;
        for (unsigned n=0;n<count;++n)
            if (begin<spans[n].end && spans[n].begin<end) return false;
        spans[count++]={begin,end};
        return true;
    };
    const uint64_t slot_offset=uint64_t(stream)*layout.slot_size;
    const uint64_t resource=layout.resource_slot+slot_offset,stride_at=layout.stride_slot+slot_offset;
    if (!add(layout.device,4) || !add(resource,4) || !add(stride_at,4)) return {};
    const auto device=read(layout.device),old=read(uint32_t(resource)),prior_stride=read(uint32_t(stride_at));
    if (!device || !*device || !old || !prior_stride) return {};
    const uint64_t dirty_at=uint64_t(*device)+layout.dirty_offset;
    const uint64_t stamp_at=uint64_t(*device)+layout.device_stamp_offset;
    const auto header_extent=uint64_t(layout.parent_offset)+4;
    if (layout.common_offset>=layout.parent_offset || layout.resource_stamp_offset>=layout.parent_offset ||
        !add(dirty_at,4) || !add(stamp_at,4) || !add(incoming,header_extent) ||
        (*old && *old!=incoming && !add(*old,header_extent))) return {};

    const uint32_t common_at=incoming+layout.common_offset;
    const auto common=read(common_at),dirty=read(uint32_t(dirty_at)),stamp=read(uint32_t(stamp_at));
    if (!common || !dirty || !stamp || (*common&layout.internal_mask)==layout.internal_mask ||
        *common>UINT32_MAX-layout.ref_step) return {};
    if ((*common&layout.type_mask)==layout.recursive_type && !(*common&layout.internal_mask)) {
        const auto parent=read(incoming+layout.parent_offset);
        if (!parent || *parent) return {};
    }
    uint32_t expected_common=*common+layout.ref_step, expected_old=0,old_stamp=0;
    if (*old) {
        const auto current=*old==incoming?std::optional(expected_common):read(*old+layout.common_offset);
        if (!current || (*current&layout.internal_mask)<layout.ref_step ||
            !((*current-layout.ref_step)&layout.release_mask)) return {};
        expected_old=*current-layout.ref_step;
        old_stamp=*old+layout.resource_stamp_offset;
        if (*old==incoming) expected_common=expected_old;
    }
    return IndexedStreamTransition{layout.device,*device,uint32_t(resource),incoming,uint32_t(stride_at),uint32_t(dirty_at),
        common_at,expected_common,*old?*old+layout.common_offset:0,expected_old,old_stamp,
        stride,*dirty|(*prior_stride==stride?layout.dirty_same:layout.dirty_changed),*stamp};
}

template<class Read>
bool MatchIndexedStreamTransition(const IndexedStreamTransition& expected,Read&& read) {
    const auto matches=[&](uint32_t address,uint32_t value) {
        const auto observed=read(address);
        return observed && *observed==value;
    };
    return matches(expected.device_address,expected.device_value) &&
        matches(expected.resource_address,expected.resource_value) && matches(expected.stride_address,expected.wanted_stride) &&
        matches(expected.dirty_address,expected.wanted_dirty) && matches(expected.incoming,expected.incoming_common) &&
        (!expected.old || (matches(expected.old,expected.old_common) &&
                          matches(expected.old_stamp,expected.stamp)));
}

} // namespace temp_recomp
