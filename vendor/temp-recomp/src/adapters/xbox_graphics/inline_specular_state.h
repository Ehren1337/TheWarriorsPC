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
// Carried forward from runtime/xdk/inline_specular_state.h.
#pragma once
#include "../../render/fragment_state.h"
#include "../../render/native_graphics_state.h"
#include <stdexcept>
namespace xdk {
// The library may enable secondary colour independently of its requested API
// flag. Retain the effective command value without rewriting that CPU table.
class InlineSpecularState {
    bool known_=false;
    uint32_t enabled_=0;
public:
    void Reset(){*this=InlineSpecularState{};}
    static bool Method(uint32_t method){return method==0x3b8;}
    void Write(uint32_t method,uint32_t value){
        if(!Method(method)||value>1)throw std::invalid_argument("Invalid inline specular enable");
        enabled_=value;known_=true;
    }
    // Native API setters drain earlier commands before updating their table.
    void ApiWrite(uint32_t state){if(state==gpu::kRsSpecularEnable)known_=false;}
    gpu::FragmentState Apply(gpu::FragmentState state)const{
        if(known_)state.specular_enabled=enabled_;
        return state;
    }
};
} // namespace xdk
