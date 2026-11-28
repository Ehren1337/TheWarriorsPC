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
// Carried forward from runtime/xdk/presentation_record_3925.h, added in 79cf58f.
// CPU-side records used by the older miniport. These helpers do not submit,
// finish or acknowledge GPU work. A native adapter must gate presentation and
// consumption on actual ordered completion before calling the consume helpers.
#pragma once
#include <cstdint>
#include <span>
#include <stdexcept>
namespace xdk {
struct PresentationLayout3925 {
    static constexpr uint32_t device_bytes=0x2b90,miniport=0x2308;
    static constexpr uint32_t interval=0x230c,queue=0x24bc,read=0x24e4,write=0x24e8;
    static constexpr uint32_t consumed=0x2518,ramps=0x251c,pending=0x2b1c;
    static constexpr uint32_t gamma_cursor=0x2b24,blank_count=0x2b28;
    static constexpr uint32_t slots=5,ramp_bytes=0x300;
};
inline void InitializeGamma3925(std::span<uint8_t>device){
    using L=PresentationLayout3925;
    if(device.size()<L::device_bytes)throw std::invalid_argument("Incomplete older device gamma storage");
    for(unsigned slot=0;slot<2;++slot)
        for(unsigned channel=0;channel<3;++channel)
            for(unsigned value=0;value<256;++value)
                device[L::ramps+slot*L::ramp_bytes+channel*256+value]=uint8_t(value);
}
// IO addresses are offsets from its validated device. Flip/Gamma are hardware
// boundaries owned by the caller; this is only the source CPU update ordering.
template<class IO>void QueueFlip3925(IO&io,uint32_t physical){
    using L=PresentationLayout3925;
    const auto index=io.Read(L::write);
    if(index>=L::slots)throw std::invalid_argument("Invalid older flip write index");
    if(io.Read(L::queue+index*8)!=0)throw std::invalid_argument("Older flip queue is full");
    io.Write(L::queue+index*8,1);io.Write(L::queue+index*8+4,physical);
    io.Write(L::write,index+1==L::slots?0:index+1);
}
template<class IO>void ConsumeImmediateFlip3925(IO&io,uint32_t physical){
    using L=PresentationLayout3925;
    const auto count=io.Read(L::consumed),slot=count&1;
    io.Flip(physical);
    if(io.Read(L::pending+slot*4)==1){
        io.Gamma(L::ramps+slot*L::ramp_bytes);
        io.Write(L::pending+slot*4,0);
    }
    io.Write(L::consumed,count+1);
}
template<class IO>bool ConsumeQueuedFlip3925(IO&io,bool eligible_field){
    using L=PresentationLayout3925;
    const auto index=io.Read(L::read);
    if(index>=L::slots)throw std::invalid_argument("Invalid older flip read index");
    if(io.Read(L::queue+index*8)!=1)return false;
    if(io.Read(L::interval)==2&&!eligible_field)return false;
    ConsumeImmediateFlip3925(io,io.Read(L::queue+index*8+4));
    io.Write(L::queue+index*8,0);
    io.Write(L::read,index+1==L::slots?0:index+1);
    return true;
}
} // namespace xdk
