// Native transaction for the strictly recognized data-acquire/wait pair.
// Caller holds serialization and stable borrowed mappings. No packet encoding.
#pragma once
#include "inline_constant_update.h"
#include "source_address_span.h"
#include <array>
namespace temp_recomp {
struct ResourceDataAccessRequest {
    uint32_t stack,resource,flags,device,device_bytes,device_pointer;
    uint32_t cursor,threshold,read_cursor,scratch,scratch_bytes;
    uint32_t refill_return,wait_return,busy_wait_return,idle_wait_return;
};
struct ResourceDataAccessPlan {
    ResourceDataAccessRequest request;
    uint32_t cursor,end;
    bool reserve,rewind;
};
template<class CanonicalAddress>
std::optional<ResourceDataAccessPlan> PlanResourceDataAccess(
    const ResourceDataAccessRequest&r,CanonicalAddress canonical) {
    if(r.stack<0x1001c || !InlineSpan(r.stack-28,40) || !InlineSpan(r.resource,12) ||
       !InlineSpan(r.device,r.device_bytes) || r.device_bytes<48 || !InlineSpan(r.device_pointer,4) ||
       !InlineSpan(r.scratch,r.scratch_bytes) || r.scratch_bytes<0x10000 ||
       !InlineSpan(r.refill_return,1) || !InlineSpan(r.wait_return,1) ||
       !InlineSpan(r.busy_wait_return,1) || !InlineSpan(r.idle_wait_return,1))return {};
    const bool reserve=(r.flags&0x10)==0,rewind=reserve&&r.cursor>=r.threshold;
    if(reserve && ((r.cursor&3) || r.cursor<r.scratch || r.read_cursor<r.scratch ||
       r.read_cursor>r.cursor || r.threshold<r.scratch ||
       uint64_t(r.threshold)>uint64_t(r.scratch)+r.scratch_bytes))return {};
    if(rewind) {
        if(r.read_cursor!=r.cursor || (r.scratch_bytes&0xfff) ||
           uint64_t(r.cursor)>uint64_t(r.scratch)+r.scratch_bytes ||
           uint64_t(r.threshold)!=uint64_t(r.scratch)+r.scratch_bytes-0x1000)return {};
    }else if(reserve && uint64_t(r.cursor)+8>uint64_t(r.scratch)+r.scratch_bytes)return {};
    struct Span{uint32_t address,bytes;};
    auto normalize=[&](uint32_t address,uint32_t n)->std::optional<Span>{
        const auto start=Normalize64MiBAddressSpan(address,n,canonical);
        if(!start)return {};
        return Span{*start,n};
    };
    std::array spans={normalize(r.stack-28,40),normalize(r.resource,12),normalize(r.device,r.device_bytes),
        normalize(r.device_pointer,4),normalize(r.scratch,r.scratch_bytes)};
    for(const auto&s:spans)if(!s)return {};
    for(unsigned i=0;i<spans.size();++i)for(unsigned j=i+1;j<spans.size();++j)
        if(InlineOverlap(spans[i]->address,spans[i]->bytes,spans[j]->address,spans[j]->bytes))return {};
    const uint32_t cursor=rewind?r.scratch:r.cursor;
    return ResourceDataAccessPlan{r,cursor,reserve?cursor+8:cursor,reserve,rewind};
}
// Admission and any pending command drain MUST precede this infallible commit.
// Services own native completion: Wait must honor each requested dependency;
// Publish consumes only the admitted reservation; Rewind reuses its existing arena.
// The adapter must establish mapping stability and resource ownership separately.
template<class Context,class Services>
void CommitResourceDataAccess(Context&ctx,const ResourceDataAccessPlan&plan,Services&io) {
    const auto&r=plan.request;
    auto push=[&](uint32_t v){ctx.esp-=4;io.Write(ctx.esp,v);};
    push(ctx.ebx);ctx.ebx=(ctx.ebx&0xffffff00u)|(r.flags&255u);push(ctx.esi);
    if(plan.reserve) {
        ctx.esi=r.device;ctx.eax=r.cursor;
        if(plan.rewind) {
            push(r.refill_return);io.Rewind(plan.cursor);ctx.eax=plan.cursor;ctx.esp+=4;
        }
        ctx.eax=plan.end;io.Publish(plan.end);
    }
    ctx.esi=io.Read(r.stack+4);
    if((ctx.ebx&0xa0)==0) {
        push(ctx.esi);push(r.wait_return);
        ctx.edx=io.Read(r.device_pointer);
        if(ctx.edx) {
            ctx.ecx=io.Read(ctx.esp+4);ctx.eax=io.Read(ctx.ecx+8);
            const bool busy=(io.Read(ctx.ecx)&0x780000)!=0;
            if(busy || ctx.eax) {
                if(busy)ctx.eax=io.Read(ctx.edx+44);
                const uint32_t stamp=ctx.eax,kind=busy?2:16;
                push(kind);push(stamp);push(busy?r.busy_wait_return:r.idle_wait_return);
                ctx.eax=io.Wait(ctx,ctx.ecx,stamp,kind);ctx.esp+=12;
            }
        }
        ctx.esp+=8;
    }
    ctx.eax=io.Read(ctx.esi+4);ctx.esi=io.Read(ctx.esp);ctx.esp+=4;
    ctx.eax|=0x80000000u;ctx.ebx=io.Read(ctx.esp);ctx.esp+=16;
}
} // namespace temp_recomp
