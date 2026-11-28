#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace temp_recomp {

struct IndexedPushStateLayout {
    uint32_t device_cell,cursor,limit,dirty,masks,states,index;
    std::array<uint32_t,2> heads;
};

struct IndexedPushStateSnapshot {
    IndexedPushStateLayout layout;
    uint32_t begin,end,limit,dirty_state,state_address,value;
};

// Predict only the two no-refill state packets and the deferred DWORD update.
// Initial setup and previous command consumption stay with the caller. Read
// is a checked ordinary metadata reader. Ring must prove the live contiguous
// span and disjointness from any unmaterialized output, through either alias.
template<class Read,class Ring>
std::optional<IndexedPushStateSnapshot> PredictIndexedPushState(const IndexedPushStateLayout& layout,
    uint32_t walked,uint32_t value,Read&& read,Ring&& ring) {
    if (!layout.device_cell || !layout.cursor || !layout.limit || !layout.dirty || !layout.masks ||
        !layout.states || layout.index>=256) return {};
    const auto device=read(layout.device_cell),start=read(layout.cursor),limit=read(layout.limit);
    if (!device || *device!=layout.cursor || !start || !*start || !limit || !*limit ||
        *start!=walked || ((*start|*limit)&3u) || *limit<*start || *limit-*start<=16 ||
        !ring(*start,*limit-*start)) return {};
    const uint64_t at_mask=uint64_t(layout.masks)+4u*layout.index;
    const uint64_t at_state=uint64_t(layout.states)+4u*layout.index;
    if (at_mask>UINT32_MAX-3u || at_state>UINT32_MAX-3u) return {};
    const auto dirty=read(layout.dirty),mask=read(uint32_t(at_mask));
    if (!dirty || !mask || !read(uint32_t(at_state))) return {};
    return IndexedPushStateSnapshot{layout,*start,*start+16,*limit,*dirty|*mask,uint32_t(at_state),value};
}

template<class Read>
bool MatchIndexedPushState(const IndexedPushStateSnapshot& plan,Read&& read) {
    const auto eq=[&](uint32_t at,uint32_t value) {
        const auto found=read(at);
        return found && *found==value;
    };
    const auto& layout=plan.layout;
    return eq(layout.device_cell,layout.cursor) && eq(layout.cursor,plan.end) &&
        eq(layout.limit,plan.limit) && eq(layout.dirty,plan.dirty_state) &&
        eq(plan.state_address,plan.value) && eq(plan.begin,layout.heads[0]) &&
        eq(plan.begin+4,plan.value) && eq(plan.begin+8,layout.heads[1]) && eq(plan.begin+12,plan.value);
}

} // namespace temp_recomp
