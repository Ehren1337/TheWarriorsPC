#pragma once
#include "../x86_guest_context.h"
#include "../local_x87_stack.h"
#include "../native_scalar_fp.h"

// Thin compatibility adapter. Implementation belongs to temp-recomp;retain the
// existing generated-function/context interface while migrating the backend.
struct X86LocalX87State {
    X86Context&ctx;
    uint32_t Top()const noexcept{return ctx.top;}
    void SetTop(uint32_t top)noexcept{ctx.top=top;}
    double Read(unsigned slot)const noexcept{return ctx.st[slot];}
    void Write(unsigned slot,double value)noexcept{ctx.st[slot]=value;}
    uint16_t Status()const noexcept{return ctx.fsw;}
};
class X86LocalX87Stack:public temp_recomp::LocalX87Stack<X86LocalX87State>{
public:
    explicit X86LocalX87Stack(X86Context&ctx)noexcept:LocalX87Stack(X86LocalX87State{ctx}){}
};
