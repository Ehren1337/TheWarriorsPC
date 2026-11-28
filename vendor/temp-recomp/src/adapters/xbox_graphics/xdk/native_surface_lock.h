// Native implementation of the strictly recognized surface-lock contract.
// The adapter owns stable mappings/serialization and native readback services.
#pragma once
#include "pixel_container_layout.h"
#include "../../../../src/render/inline_constant_update.h"
#include "../../../../src/render/source_address_span.h"
#include <array>
namespace xdk {
struct NativeSurfaceLockPlan {
    uint32_t stack, resource, face, level, locked, rect, flags, format_table, entry;
    uint32_t format, size, bits;
    PixelContainerLayout layout;
};
template<class IO>
std::optional<NativeSurfaceLockPlan> PlanNativeSurfaceLock(uint32_t stack,uint32_t entry,uint32_t table,IO& io) {
    using namespace temp_recomp;
    if(stack<0x10058 || !InlineSpan(stack-88,116) || !InlineSpan(entry,155) || !InlineSpan(table,256) ||
       !io.Mapped(stack-88,116)||!io.Mapped(table,256))return {};
    NativeSurfaceLockPlan p{};
    p.stack=stack;p.entry=entry;p.format_table=table;
    p.resource=io.Read(stack+4);p.face=io.Read(stack+8);p.level=io.Read(stack+12);
    p.locked=io.Read(stack+16);p.rect=io.Read(stack+20);p.flags=io.Read(stack+24);
    if(!InlineSpan(p.resource,20) || !InlineSpan(p.locked,8) || (p.rect&&!InlineSpan(p.rect,8)) ||
       !io.Mapped(p.resource,20)||!io.Mapped(p.locked,8)||(p.rect&&!io.Mapped(p.rect,8)))return {};
    struct Span {uint32_t address,bytes;};
    auto normalize=[&](uint32_t address,uint32_t n)->std::optional<Span>{
        auto start=Normalize64MiBAddressSpan(address,n,[&](uint32_t a){return io.Canonical(a);});
        if(!start)return {};return Span{*start,n};
    };
    std::array ranges={normalize(stack-88,116),normalize(p.resource,20),normalize(p.locked,8),
        normalize(table,256),p.rect?normalize(p.rect,8):std::optional<Span>{Span{0,0}}};
    for(const auto&r:ranges)if(!r)return {};
    for(unsigned i=0;i<ranges.size();++i)for(unsigned j=i+1;j<ranges.size();++j)
        if(ranges[i]->bytes&&ranges[j]->bytes&&InlineOverlap(ranges[i]->address,ranges[i]->bytes,ranges[j]->address,ranges[j]->bytes))return {};
    const uint32_t common=io.Read(p.resource),type=common&0x70000;
    if(!(common&0xffff) || (type!=0x40000&&type!=0x50000))return {};
    p.format=io.Read(p.resource+12);p.size=io.Read(p.resource+16);
    const uint8_t descriptor=io.Read8(table+((p.format>>8)&255));p.bits=descriptor&0x3c;
    auto layout=CalculatePixelContainerLayout(io.Read(p.resource+4),p.format,p.size,p.face,p.level,descriptor);
    if(!layout)return {};p.layout=*layout;
    return p;
}
// Preserve the recognized ABI and observable scratch stores. Storage arithmetic
// is computed once by the shared renderer helper, not by replaying GPU commands.
template<class Context,class IO>
void CommitNativeSurfaceLock(Context&ctx,const NativeSurfaceLockPlan&p,IO&io) {
    const uint32_t s=p.stack,h=s-48;
    const uint32_t ebx_flags=(ctx.ebx&0xffffff00u)|(p.flags&255);
    io.Write(s-4,ctx.ecx);io.Write(s-8,ctx.ebx);io.Write(s-12,ctx.esi);
    // The original helper's outputs reuse API argument slots and saved ECX.
    io.Write(s-16,s+12);io.Write(s-20,s+8);io.Write(s-24,s-4);
    io.Write(s-28,s+4);io.Write(s-32,s+24);io.Write(s-36,p.level);
    io.Write(s-40,p.face);io.Write(s-44,p.resource);io.Write(s-48,p.entry+63);
    io.Write(h-28,ebx_flags);io.Write(h-32,p.resource);io.Write(h-36,ctx.edi);
    io.Write(h-20,p.layout.data);io.Write(h-16,p.bits);
    if(!p.size) {
        io.Write(h-40,ctx.ebp);
        const uint32_t kind=(p.format>>8)&255,minimum=(kind==12||kind==14||kind==15)?2:0;
        io.Write(h-8,minimum);
        auto lower=[](uint32_t n,uint32_t levels){return n>levels?n-levels:0;};
        if(p.face) {
            io.Write(h-24,lower((p.format>>24)&15,(p.format>>16)&15));
            io.Write(h-12,lower(p.format>>28,(p.format>>16)&15));
            io.Write(h-4,0);
        }
        if(p.level)io.Write(h+4,0);
    }
    io.Write(s+8,p.layout.format);io.Write(s+12,p.layout.size);
    io.Write(s+24,p.layout.data);io.Write(s+4,p.layout.pitch);io.Write(s-4,p.layout.slice_bytes);
    uint32_t data=p.layout.data;if(p.flags&0x40)data|=0xf0000000u;
    if(p.rect) {
        const uint32_t left=io.Read(p.rect),top=io.Read(p.rect+4);
        data+=top*p.layout.pitch+((p.bits*left)>>3);
        ctx.eax=p.layout.pitch;ctx.edx=p.locked;
    }else {ctx.eax=p.locked;ctx.edx=p.layout.pitch;}
    io.Write(p.locked,p.layout.pitch);io.Write(p.locked+4,data);
    ctx.ecx=p.layout.slice_bytes;ctx.esp=s+28;
}
template<class Context,class IO>
bool ExecuteNativeSurfaceLock(Context&ctx,uint32_t entry,uint32_t table,IO&io) {
    if(!PlanNativeSurfaceLock(ctx.esp,entry,table,io))return false;
    io.Drain();
    auto p=PlanNativeSurfaceLock(ctx.esp,entry,table,io);if(!p)return false;
    const uint32_t span=p->size?((p->size>>24)+1)*64*(((p->size>>12)&4095)+1):0;
    if(p->flags&0x20)io.SyncLate(p->resource,span);
    else {io.Drain();io.Sync(p->resource,span);io.MarkDirty(p->resource);}
    auto ready=PlanNativeSurfaceLock(ctx.esp,entry,table,io);if(!ready)return false;
    // Readback may change data backing, never the request identity or flags.
    if(p->resource!=ready->resource||p->face!=ready->face||p->level!=ready->level||
       p->locked!=ready->locked||p->rect!=ready->rect||p->flags!=ready->flags)return false;
    CommitNativeSurfaceLock(ctx,*ready,io);return true;
}
} // namespace xdk
