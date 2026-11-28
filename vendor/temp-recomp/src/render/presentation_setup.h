// Native presentation uses the host-owned front/back sequence. The source
// bootstrap must describe that same sequence before its reservation is consumed.
#pragma once
#include "inline_constant_update.h"
#include <cstdint>
#include <optional>
namespace temp_recomp {
struct PresentationSetupRequest {
    uint32_t device,device_bytes,count_offset,buffers,host_buffers;
    uint32_t cursor,threshold,read_cursor,scratch,scratch_bytes,stack;
};
struct PresentationSetupPlan {uint32_t cursor,end,buffers;};
template<class CanonicalAddress>
inline std::optional<PresentationSetupPlan> PlanPresentationSetup(
    const PresentationSetupRequest&r,CanonicalAddress canonical) {
    if(r.buffers<2 || r.buffers>3 || r.buffers!=r.host_buffers ||
       r.count_offset>r.device_bytes || r.device_bytes-r.count_offset<4 ||
       !InlineSpan(r.device,r.device_bytes) || !InlineSpan(r.scratch,r.scratch_bytes) ||
       !InlineSpan(r.stack,0x68) || (r.cursor&3) || r.cursor<r.scratch ||
       r.read_cursor<r.scratch || r.read_cursor>r.cursor || r.cursor>=r.threshold ||
       r.threshold>uint64_t(r.scratch)+r.scratch_bytes ||
       uint64_t(r.cursor)+16>uint64_t(r.scratch)+r.scratch_bytes)return {};
    struct Span {uint32_t address,bytes;};
    // The provider proves the COMPLETE span, not merely equal endpoint maps.
    auto span=[&](uint32_t a,uint32_t n)->std::optional<Span>{
        const auto first=canonical(a,n);
        if(!first || uint64_t(*first)+n>UINT32_MAX)return {};
        return Span{*first,n};
    };
    auto device=span(r.device,r.device_bytes),scratch=span(r.scratch,r.scratch_bytes),stack=span(r.stack,0x68);
    if(!device||!scratch||!stack)return {};
    auto overlaps=[](Span a,Span b){return InlineOverlap(a.address,a.bytes,b.address,b.bytes);};
    if(overlaps(*device,*scratch)||overlaps(*device,*stack)||overlaps(*scratch,*stack))return {};
    return PresentationSetupPlan{r.cursor,r.cursor+16,r.buffers};
}
} // namespace temp_recomp
