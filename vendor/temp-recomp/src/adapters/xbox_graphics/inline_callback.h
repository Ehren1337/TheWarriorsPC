/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from runtime/xdk/inline_callback.h, added in 4a770d5.
#pragma once
#include "../../runtime/cpu/x86_context.h"
#include <span>
#include <optional>
#include <stdexcept>
#include <xmmintrin.h>
namespace xdk {
struct InlineCallback {uint32_t words=0,flags=0,function=0,context=0;};
inline std::optional<InlineCallback>ReadInlineCallback(std::span<const uint32_t>w){
    if(w.size()<5||w[0]!=0x81d8c)return {};
    if(w[3]==0x40100&&w[4]==6)return InlineCallback{5,0,w[1],w[2]};
    if(w.size()>=7&&w[3]==0x40110&&w[4]==0&&w[5]==0x40100&&w[6]==7)
        return InlineCallback{7,1,w[1],w[2]};
    return {};
}
// An inline GPU interrupt has no right to alter the interrupted CPU's register
// state. Run the real guest callback only after real completion; no fake signal.
template<class Complete,class Invoke>
void InvokeInlineCallback(const InlineCallback&r,X86Context&ctx,bool&active,
    Complete&&complete,Invoke&&invoke){
    if(active||!r.function||r.flags>1)throw std::invalid_argument("Invalid inline GPU callback");
    struct Guard {X86Context&ctx;X86Context saved;bool&active;unsigned csr;
        Guard(X86Context&c,bool&a):ctx(c),saved(c),active(a),csr(_mm_getcsr()){active=true;}
        ~Guard(){ctx=saved;active=false;_mm_setcsr(csr);}
    }guard(ctx,active);
    complete();invoke(r.function,r.context);
}
} // namespace xdk
