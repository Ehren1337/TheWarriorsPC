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
// Carried forward from runtime/xdk/buffer_return_patch.h, added in 4a770d5.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
namespace xdk {
struct BufferReturnPatch {uint32_t source=0,destination=0,buffer=0,continuation=0;};
// Complete source envelope:32-bit 1x1 blit,JUMP,NOP,optionally bracketed by waits.
// Both forms copy the original continuation before executing the external buffer.
// Recognize a command-buffer return-link copy,not an arbitrary image blit.
inline std::optional<BufferReturnPatch> ReadBufferReturnPatch(std::span<const uint32_t>w,
        uint32_t at,uint32_t format,uint32_t pitch,uint32_t operation,uint32_t low,uint32_t physical){
    const bool waited=w.size()==13;
    if(!waited&&w.size()!=9)return {};
    const unsigned base=waited?2:0,jump=waited?11:7;
    if((waited&&(w[0]!=0x40110||w[1]||w[9]!=0x40110||w[10]))||
       w[base]!=0x86308||w[base+3]!=0xc4300||w[base+6]!=0x10001||
       w[jump+1]!=0x100||(w[jump]&3)!=1)return {};
    if((format!=10&&format!=11)||operation!=3||(pitch&3)||(pitch>>16&3)||
       (pitch&0xffff)<64||(pitch>>16)<64)
        throw std::invalid_argument("Buffer return copy requires exact32-bit SRCCOPY surfaces:format="+std::to_string(format)+",pitch="+std::to_string(pitch)+",operation="+std::to_string(operation));
    if((w[base+1]|w[base+2])&63||w[base+4]>=16||w[base+5]>=16||(at&3)||at<low||physical<4||uint64_t(at)+w.size_bytes()>physical)
        throw std::invalid_argument("Unsupported buffer return-copy offsets");
    const uint64_t src=uint64_t(w[base+1])+w[base+4]*4,dst=uint64_t(w[base+2])+w[base+5]*4;
    const uint32_t buffer=w[jump]&~3u;
    if(src<low||dst<low||buffer<low||src+4>physical||dst+4>physical||
       buffer>physical-4||dst<buffer||dst-buffer>(1u<<22)||src==dst)
        throw std::invalid_argument("Buffer return-copy address/extent invalid");
    return BufferReturnPatch{uint32_t(src),uint32_t(dst),buffer,(at+(jump+1)*4)|1};
}
}
