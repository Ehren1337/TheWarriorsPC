// Execute only compiler-qualified virtual semaphore callbacks. IO verifies
// original compiled routing, stable mapped storage and actual kernel ownership.
// Caller must complete prior GPU work before entering this operation.
#pragma once
#include <cstdint>
#include <algorithm>
#include <utility>
#include <optional>
#include <stdexcept>
#include <span>
namespace temp_recomp {
struct NativeSemaphoreCallbackPlan {
    uint32_t method,release,convert,context,handle,stack,tls_index;
};
namespace native_callback_detail {
inline bool Span(uint32_t at,uint32_t size){return at>=0x10000&&size&&uint64_t(at)+size<=0x100000000ull;}
inline bool Overlap(uint32_t a,uint32_t n,uint32_t b,uint32_t m){return uint64_t(a)<uint64_t(b)+m&&uint64_t(b)<uint64_t(a)+n;}
}
template<class Methods,class Dispatches,class IO>
std::optional<NativeSemaphoreCallbackPlan> PlanNativeSemaphoreCallback(uint32_t function,uint32_t context,uint32_t stack,uint32_t fs,const Methods&methods,const Dispatches&dispatches,IO&io){
    using namespace native_callback_detail;
    auto mapped=[&](uint32_t at,uint32_t n){return Span(at,n)&&io.Mapped(at,n);};
    const auto d=std::find_if(dispatches.begin(),dispatches.end(),[&](const auto&v){return v.entry==function;});
    if(d==dispatches.end()||d->vtable_offset>124||d->vtable_offset%4||stack<0x10028||!mapped(stack-40,40)||!mapped(context,4)||!io.Original(function)||!io.OriginalKernelServices())return {};
    const auto table=io.Read(context);if(uint64_t(table)+d->vtable_offset>UINT32_MAX||!mapped(table+d->vtable_offset,4))return {};
    const auto target=io.Read(table+d->vtable_offset);const auto m=std::find_if(methods.begin(),methods.end(),[&](const auto&v){return v.method==target;});
    if(m==methods.end()||m->handle_offset<4||m->handle_offset>124||m->handle_offset%4||uint64_t(context)+m->handle_offset>UINT32_MAX||!mapped(context+m->handle_offset,4))return {};
    for(uint32_t entry:{m->method,m->release,m->convert,m->set_error})if(!io.Original(entry))return {};
    (void)fs; // The original success path never reads TLS.
    for(auto [at,n]:{std::pair{context,4u},std::pair{context+m->handle_offset,4u},std::pair{table+d->vtable_offset,4u}})
        if(Overlap(stack-40,40,at,n))return {};
    const auto handle=io.Read(context+m->handle_offset);
    if(!io.PrepareSignal(handle,stack-40,40,0))return {};
    return NativeSemaphoreCallbackPlan{m->method,m->release,m->convert,context,handle,stack,m->tls_index};
}
template<class IO>
uint32_t NativeSemaphoreCallbackErrorWord(uint32_t fs,uint32_t index_word,IO&io){
    using namespace native_callback_detail;
    auto mapped=[&](uint32_t at,uint32_t n){return Span(at,n)&&io.Mapped(at,n);};
    if(uint64_t(fs)+0x2c>0x100000000ull||!mapped(fs+4,4)||!mapped(fs+0x24,8)||!mapped(index_word,4))throw std::runtime_error("Native callback error TLS roots unavailable");
    const auto array=io.Read(fs+4),index=io.Read(index_word);
    // Original x86 addressing intentionally wraps for negative Xbox TLS indices.
    const uint32_t slot_word=array+index*4u;
    if(!mapped(slot_word,4))throw std::runtime_error("Native callback error TLS slot unavailable");
    const uint32_t error=io.Read(slot_word)+8u;
    if(!mapped(error,4))throw std::runtime_error("Native callback error TLS destination unavailable");
    return error;
}
template<class Context,class Methods,class Dispatches,class IO>
bool ExecuteNativeSemaphoreCallback(Context&ctx,uint32_t function,uint32_t context,const Methods&methods,const Dispatches&dispatches,IO&io,uint32_t&result){
    auto p=PlanNativeSemaphoreCallback(function,context,ctx.esp,ctx.fs_base,methods,dispatches,io);if(!p)return false;
    const auto s=p->stack;
    // Preserve expired stack contents that the original CallGuest/wrappers leave.
    // No guest stack is activated and no recompiled/kernel-export calls execute.
    io.Write(s-4,p->context);io.Write(s-8,0xfffffff0u);io.Write(s-12,0);io.Write(s-16,1);io.Write(s-20,p->handle);io.Write(s-24,p->method+13);
    io.Write(s-28,0);io.Write(s-32,1);io.Write(s-36,p->handle);io.Write(s-40,p->release+18);
    ctx.last_icall=p->method;
    const uint32_t status=io.Signal(p->handle);
    if(int32_t(status)<0){const auto error=io.Error(status);io.Write(s-28,status);io.Write(s-32,p->release+33);io.Write(s-36,error);io.Write(s-40,p->convert+18);const auto word=NativeSemaphoreCallbackErrorWord(ctx.fs_base,p->tls_index,io);io.Write(word,io.Read(s-36));result=0;}
    else result=1;
    return true;
}
}
