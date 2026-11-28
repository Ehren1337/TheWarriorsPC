// Whole recognized producer: native records with the original reservation and
// forward-copy behavior. No new lock,drain,allocation,queue or image buffer.
#pragma once
#include "native_uniform_admission.h"
#include <stdexcept>
namespace temp_recomp {
template<class Context,class Host>
inline void ProduceUniformRecord(Context&ctx,Host&host,uint32_t reserve_return_pc,uint32_t large_return_pc) {
    auto reject=[] {throw std::runtime_error("Native uniform record contract rejected; original packet writer disabled");};
    const uint32_t entry=ctx.esp;
    if(!host.Ready()||entry<0x1000c||!InlineSpan(entry-12,24)||ctx.df||
       ctx.eax>UINT32_MAX-3)reject();
    ctx.esp-=4;host.Write(ctx.esp,ctx.ebx);ctx.esp-=4;host.Write(ctx.esp,ctx.esi);
    ctx.esi=ctx.eax;ctx.eax=ctx.esi+3;ctx.esp-=4;host.Write(ctx.esp,ctx.edi);
    if(ctx.eax<128){ctx.eax=host.Cursor();if(ctx.eax>=host.Threshold()){
        ctx.esp-=4;host.Write(ctx.esp,reserve_return_pc);host.Reserve(ctx);
    }}else{
        if(!large_return_pc)reject();
        ctx.esp-=4;host.Write(ctx.esp,ctx.eax);ctx.esp-=4;host.Write(ctx.esp,large_return_pc);host.ReserveLarge(ctx);
    }
    if(ctx.esp!=entry-12)reject();
    const uint32_t first=host.Read(ctx.esp+16)+96u,words=ctx.esi;
    const uint32_t source=host.Read(ctx.esp+20),header=ctx.eax;
    const size_t bytes=temp_uniform_record_bytes(first,words,host.VectorCount());
    if(!bytes||bytes>UINT32_MAX||!host.Reserved(header,uint32_t(bytes))||
       !NativeUniformHeaderEligible(first,words,host.VectorCount(),source,header,ctx.esp,ctx.df!=0,
           [&](uint32_t a){return host.Canonical(a);}))reject();
    host.Write(header,TEMP_UNIFORM_RECORD_KIND);host.Write(header+4,first);host.Write(header+8,words);
    ctx.eax=header+12;ctx.edx=words*4;ctx.ebx=ctx.edx;ctx.ecx=words;ctx.esi=source;ctx.edi=ctx.eax;
    host.CopyForward(ctx);
    ctx.ecx=ctx.ebx&3;ctx.edi=host.Read(ctx.esp);ctx.esp+=4;ctx.edx+=ctx.eax;
    ctx.esi=host.Read(ctx.esp);ctx.esp+=4;host.Publish(ctx.edx);ctx.ebx=host.Read(ctx.esp);ctx.esp+=8;
}
} // namespace temp_recomp
