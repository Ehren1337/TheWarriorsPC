// Admission for strictly recognized vertex-data writers. Caller owns the lock.
#pragma once
#include "inline_constant_update.h"
#include "vertex_attribute_writer.h"
#include <array>
namespace temp_recomp {
struct VertexAttributeRequest {
    VertexAttributeWriterKind kind;
    uint32_t slot,stack,cursor,threshold,read_cursor,scratch,scratch_bytes;
    uint32_t device,device_bytes,device_pointer,refill_return_pc;
};
struct VertexAttributePlan {uint32_t slot,cursor,end,stack_bytes,saved_bytes;bool rewind;};
// Keep this hot admission and its address normalization together. The complete
// rejection logic stays intact; outlining these helpers adds per-update calls.
template<class CanonicalAddress>
#if defined(__clang__) || defined(__GNUC__)
__attribute__((always_inline)) inline
#elif defined(_MSC_VER)
__forceinline
#else
inline
#endif
std::optional<VertexAttributePlan> PlanVertexAttributeUpdate(const VertexAttributeRequest&r,CanonicalAddress canonical) {
    const unsigned kind=unsigned(r.kind);
    if(kind>=4)return {};
    const uint32_t slot=(kind==1&&r.slot==UINT32_MAX)?0:r.slot;
    if(slot>=16)return {};
    constexpr uint32_t packet_bytes[]={12,20,8,8},argument_bytes[]={12,20,20,8};
    const uint32_t saved=kind==3?8:4;
    if(!InlineSpan(r.device,r.device_bytes)||!InlineSpan(r.device_pointer,4)||
       !InlineSpan(r.scratch,r.scratch_bytes)||r.scratch_bytes<0x10000||
       (r.cursor&3)||r.cursor<r.scratch||r.read_cursor<r.scratch||r.read_cursor>r.cursor||
       r.threshold>uint64_t(r.scratch)+r.scratch_bytes||r.threshold<r.scratch)return {};
    const bool rewind=r.cursor>=r.threshold;
    if(rewind) {
        if(r.read_cursor!=r.cursor||(r.scratch_bytes&0xfff)||
           uint64_t(r.cursor)>uint64_t(r.scratch)+r.scratch_bytes||
           uint64_t(r.threshold)!=uint64_t(r.scratch)+r.scratch_bytes-0x1000||
           !InlineSpan(r.refill_return_pc,1))return {};
    }else if(uint64_t(r.cursor)+packet_bytes[kind]>uint64_t(r.scratch)+r.scratch_bytes)return {};
    const uint32_t below=saved+(rewind?4:0),stack_bytes=below+4+argument_bytes[kind];
    if(r.stack<0x10000+below||!InlineSpan(r.stack-below,stack_bytes))return {};
    struct Span{uint32_t start,bytes;};
    auto normalize=[&](uint32_t address,uint32_t n)
#if defined(__clang__) || defined(__GNUC__)
        __attribute__((always_inline))
#endif
        ->std::optional<Span>{
        const uint32_t start=canonical(address);
        if(uint64_t(start)+n>UINT32_MAX||canonical(address+n-1)!=start+n-1)return {};
        return Span{start,n};
    };
    std::array spans={normalize(r.stack-below,stack_bytes),normalize(r.scratch,r.scratch_bytes),
                      normalize(r.device,r.device_bytes),normalize(r.device_pointer,4)};
    for(const auto&s:spans)if(!s)return {};
    for(unsigned i=0;i<spans.size();++i)for(unsigned j=i+1;j<spans.size();++j)
        if(InlineOverlap(spans[i]->start,spans[i]->bytes,spans[j]->start,spans[j]->bytes))return {};
    const uint32_t cursor=rewind?r.scratch:r.cursor;
    return VertexAttributePlan{slot,cursor,cursor+packet_bytes[kind],argument_bytes[kind],saved,rewind};
}
} // namespace temp_recomp
