// CPU-side native record producer for an automatically recognized writer/site.
// The host retains original reservations,borrowed memory and publication order.
#pragma once
#include "stack_uniform_admission.h"
#include <stdexcept>
namespace temp_recomp {
template<uint32_t First,uint32_t Words,uint32_t Delta,class Context,class Host>
inline void ProduceStackUniform(Context&ctx,Host&host,uint32_t reserve_return_pc) {
    auto reject=[] {throw std::runtime_error("Native stack uniform contract rejected; original writer disabled at this site");};
    const uint32_t entry_stack=ctx.esp;
    if(!host.Ready() || entry_stack<0x1000c ||
       !InlineSpan(entry_stack-12,12+Delta+Words*4) || ctx.df || ctx.eax!=Words ||
       host.Read(entry_stack+4)+96u!=First || host.Read(entry_stack+8)!=entry_stack+Delta)reject();
    ctx.esp-=4;host.Write(ctx.esp,ctx.ebx);
    ctx.esp-=4;host.Write(ctx.esp,ctx.esi);ctx.esi=ctx.eax;ctx.eax=ctx.esi+3;
    ctx.esp-=4;host.Write(ctx.esp,ctx.edi);
    ctx.eax=host.Cursor();
    if(ctx.eax>=host.Threshold()) {
        ctx.esp-=4;host.Write(ctx.esp,reserve_return_pc);host.Reserve(ctx);
    }
    const uint32_t header=ctx.eax;
    if(ctx.esp!=entry_stack-12 || ctx.esi!=Words || ctx.df ||
       host.Read(ctx.esp+16)+96u!=First || host.Read(ctx.esp+20)!=entry_stack+Delta ||
       !host.Reserved(header,12+Words*4) ||
       !StackUniformHeaderEligible<First,Words,Delta>(host.VectorCount(),ctx.esp,header,false,
           [&](uint32_t a){return host.Canonical(a);}))reject();
    host.Write(header,TEMP_UNIFORM_RECORD_KIND);host.Write(header+4,First);host.Write(header+8,Words);
    host.Copy(header+12,entry_stack+Delta,Words*4);
    ctx.eax=header+12;ctx.ecx=0;ctx.edx=ctx.eax+Words*4;
    ctx.edi=host.Read(ctx.esp);ctx.esp+=4;
    ctx.esi=host.Read(ctx.esp);ctx.esp+=4;
    host.Publish(ctx.edx);
    ctx.ebx=host.Read(ctx.esp);ctx.esp+=8;
}
} // namespace temp_recomp
