// Existing-storage branch of an automatically recognized large constant writer.
// The caller owns its device lock, borrowed memory and original fallback.
#pragma once
#include "inline_constant_update.h"
namespace temp_recomp {
template<class CanonicalAddress>
std::optional<InlineConstantPlan> PlanInlineConstantLarge(
    const InlineConstantRequest& r,uint32_t vectors,uint32_t device_cell,
    uint32_t reserve_return_pc,CanonicalAddress canonical) {
    if(r.backward || r.words<128 || r.words>2044 || (r.words&3) ||
       r.first>=vectors || r.words/4>vectors-r.first ||
       r.stack<0x10018 || !InlineSpan(r.stack-24,36) ||
       !InlineSpan(r.source,r.words*4) || !InlineSpan(r.scratch,r.scratch_bytes) ||
       !InlineSpan(r.device,r.device_bytes) || !InlineSpan(device_cell,4) ||
       !InlineSpan(reserve_return_pc,1) || (r.cursor&3) ||
       r.read_cursor<r.scratch || r.read_cursor>r.cursor ||
       r.cursor<r.scratch || r.threshold>uint64_t(r.scratch)+r.scratch_bytes)return {};
    const uint64_t end=uint64_t(r.cursor)+12+uint64_t(r.words)*4;
    // Companion compares the entire reservation against threshold+512.
    // Overflow/allocation branches always keep original execution.
    if(uint64_t(r.threshold)+512>UINT32_MAX ||
       end>=uint64_t(r.threshold)+512 ||
       end>uint64_t(r.scratch)+r.scratch_bytes)return {};
    struct Span {uint32_t address,bytes;};
    Span spans[]={{r.source,r.words*4},{r.scratch,r.scratch_bytes},
                  {r.stack-24,36},{r.device,r.device_bytes},{device_cell,4}};
    for(auto& span:spans){
        const uint32_t at=canonical(span.address);
        if(uint64_t(at)+span.bytes>UINT32_MAX ||
           canonical(span.address+span.bytes-1)!=at+span.bytes-1)return {};
        span.address=at;
    }
    for(unsigned i=0;i<5;++i)for(unsigned j=i+1;j<5;++j)
        if(InlineOverlap(spans[i].address,spans[i].bytes,spans[j].address,spans[j].bytes))return {};
    return InlineConstantPlan{r.first,r.words,r.source,r.cursor,uint32_t(end),r.stack};
}
} // namespace temp_recomp
