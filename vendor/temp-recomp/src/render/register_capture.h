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
// Carried forward from the project's bundled runtime/gpu/register_capture.h.
// Pack native float4 register rows into caller-owned storage. No allocation.
#pragma once
#include "vertex_layout.h"
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace temp_recomp {
inline size_t PackedFloat4Bytes(uint32_t count,uint16_t mask) {
    const uint64_t bytes=uint64_t(count)*std::popcount(mask)*16;
    if(bytes>SIZE_MAX)throw std::length_error("Packed register size overflow");
    return size_t(bytes);
}
inline void PackFloat4RegistersInto(std::span<const float> rows,uint32_t count,
                                    uint16_t mask,std::span<uint8_t> output) {
    if(count>rows.size()/64)throw std::invalid_argument("Short float4 register rows");
    const size_t bytes=PackedFloat4Bytes(count,mask);
    if(bytes>output.size())throw std::invalid_argument("Short packed register output");
    if(!bytes)return;
    if(mask==0xffff){std::memcpy(output.data(),rows.data(),bytes);return;}
    struct Run {uint8_t from,to,bytes;};
    std::array<Run,8> runs{};unsigned used=0,offset=0;
    for(uint32_t bits=mask;bits;){
        const unsigned first=std::countr_zero(bits),slots=std::countr_one(bits>>first);
        runs[used++]={uint8_t(first*16),uint8_t(offset),uint8_t(slots*16)};
        offset+=slots*16;bits&=~(((1u<<slots)-1)<<first);
    }
    const auto* source=reinterpret_cast<const uint8_t*>(rows.data());
    auto copy_rows=[&]<size_t Bytes>(Run run){
        for(uint32_t row=0;row<count;++row)
            std::memcpy(output.data()+size_t(row)*offset+run.to,
                        source+size_t(row)*256+run.from,Bytes);
    };
    for(unsigned i=0;i<used;++i)switch(runs[i].bytes){
        case 16:copy_rows.template operator()<16>(runs[i]);break;
        case 32:copy_rows.template operator()<32>(runs[i]);break;
        case 48:copy_rows.template operator()<48>(runs[i]);break;
        case 64:copy_rows.template operator()<64>(runs[i]);break;
        default:
            for(uint32_t row=0;row<count;++row)
                std::memcpy(output.data()+size_t(row)*offset+runs[i].to,
                            source+size_t(row)*256+runs[i].from,runs[i].bytes);
    }
}
}
namespace temp_recomp {
inline gpu::VertexLayoutDescription PackedFloat4VertexLayout(uint16_t mask) {
    gpu::VertexLayoutDescription layout;
    for (unsigned slot=0;slot<16;++slot)
        if (mask>>slot&1) {
            layout.inputs[slot]={0,layout.stream_stride[0],gpu::VertexFormat::Float4};
            layout.stream_stride[0]+=16;
        }
    return layout;
}
}
