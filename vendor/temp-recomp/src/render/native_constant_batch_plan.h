// Admission for several direct native updates sharing an existing host-owned
// inline arena. No command encoding, memory access, allocation or publication.
#pragma once
#include "inline_constant_update.h"
#include "source_address_span.h"
#include <array>
#include <span>
namespace temp_recomp {
struct NativeBatchSpan {uint32_t address,bytes;};
struct NativeConstantBatchArena {
    uint32_t cursor,read_cursor,threshold,scratch,scratch_bytes,device,device_bytes;
};
struct NativeConstantBatchExtent {uint32_t begin,end;bool rewind;};
template<size_t Count>struct NativeConstantBatchPlan {
    std::array<NativeConstantBatchExtent,Count>extents;
    uint32_t threshold;
};
// Caller must hold serialization across admission, the ordered drain and all
// consumption. Every span must have stable readable/writable backing. Canonical
// mapping must be unit-stride within64MiB regions; every crossing is checked.
// This models the current host's no-allocation refill contract: an existing
// page-sized arena >=64KiB, with4KiB guard. Source/input spans must survive any
// rewind; caller writes may not alias each other, inputs, device or arena.
// A returned plan is borrowed evidence, not retained ownership or a GPU lease.
template<size_t Count,class Canonical>
inline std::optional<NativeConstantBatchPlan<Count>> PlanNativeConstantBatch(
    const NativeConstantBatchArena&r,const std::array<uint32_t,Count>&bytes,
    std::span<const NativeBatchSpan>reads,std::span<const NativeBatchSpan>writes,
    Canonical canonical){
    static_assert(Count>0&&Count<=8);
    constexpr size_t max_spans=8;
    if(reads.size()>max_spans||writes.size()>max_spans||r.scratch_bytes<0x10000||
       (r.scratch_bytes&0xfff)||!InlineSpan(r.scratch,r.scratch_bytes)||
       !InlineSpan(r.device,r.device_bytes)||(r.cursor&3)||(r.read_cursor&3)||
       r.read_cursor<r.scratch||r.read_cursor>r.cursor||
       r.cursor<r.scratch||uint64_t(r.cursor)>uint64_t(r.scratch)+r.scratch_bytes||
       uint64_t(r.threshold)!=uint64_t(r.scratch)+r.scratch_bytes-0x1000)return {};
    auto normalize=[&](NativeBatchSpan s)->std::optional<NativeBatchSpan>{
        if(!InlineSpan(s.address,s.bytes))return {};
        auto p=Normalize64MiBAddressSpan(s.address,s.bytes,canonical);
        if(!p)return {};return NativeBatchSpan{*p,s.bytes};
    };
    auto arena=normalize({r.scratch,r.scratch_bytes}),device=normalize({r.device,r.device_bytes});
    if(!arena||!device)return {};
    auto overlap=[](NativeBatchSpan a,NativeBatchSpan b){return InlineOverlap(a.address,a.bytes,b.address,b.bytes);};
    if(overlap(*arena,*device))return {};
    std::array<NativeBatchSpan,max_spans>in,out;
    for(size_t i=0;i<reads.size();++i){auto p=normalize(reads[i]);if(!p||overlap(*p,*arena)||overlap(*p,*device))return {};in[i]=*p;}
    for(size_t i=0;i<writes.size();++i){auto p=normalize(writes[i]);if(!p||overlap(*p,*arena)||overlap(*p,*device))return {};
        for(size_t j=0;j<reads.size();++j)if(overlap(*p,in[j]))return {};
        for(size_t j=0;j<i;++j)if(overlap(*p,out[j]))return {};
        out[i]=*p;
    }
    NativeConstantBatchPlan<Count>plan{};plan.threshold=r.threshold;uint32_t cursor=r.cursor;
    for(size_t i=0;i<Count;++i){
        if(!bytes[i]||(bytes[i]&3)||bytes[i]>0x1000)return {};
        const bool rewind=cursor>=r.threshold;
        if(rewind)cursor=r.scratch;
        if(uint64_t(cursor)+bytes[i]>uint64_t(r.scratch)+r.scratch_bytes)return {};
        plan.extents[i]={cursor,cursor+bytes[i],rewind};cursor+=bytes[i];
    }
    return plan;
}
} // namespace temp_recomp
