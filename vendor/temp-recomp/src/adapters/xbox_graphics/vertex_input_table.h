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
// Carried forward from runtime/xdk/vertex_input_table.h.
#pragma once
#include "vertex_layout_source.h"
#include <algorithm>
#include <limits>
#include <utility>
#include <span>
#include <cstring>
#include <cstdio>
#include <stdexcept>
namespace xdk {
using VertexInputTable5849=std::array<uint32_t,64>;
// Snapshot the reviewed CPU input records, not a prepared GPU command stream.
inline std::shared_ptr<gpu::VertexShader> CaptureVertexInputTable5849(
    const VertexInputTable5849& table,uint32_t handle){
    auto shader=std::make_shared<gpu::VertexShader>();shader->handle=handle;
    for(unsigned reg=0;reg<16;++reg){
        // D3DVERTEXSHADERINPUT: stream, offset, format, then a tessellation type byte and source byte. The two bytes
        // after them are padding the library never reads (Call of Duty 3 leaves heap fill there).
        const auto stream=table[reg*4],offset=table[reg*4+1],type=table[reg*4+2],tess=table[reg*4+3]&0xFFFFu;
        gpu::VertexFormat format;
        if(!DecodeVertexFormat(type,format))throw std::invalid_argument("Unknown native input-table format");
        if(format==gpu::VertexFormat::None)continue;
        if(stream>=16||tess){
            char text[160];
            std::snprintf(text,sizeof(text),"Unsupported native input-table stream/tessellator: register %u stream %u offset %u format %08X tessellation %08X",
                          reg,stream,offset,type,tess);
            throw std::invalid_argument(text);
        }
        const auto bytes=gpu::StorageOf(format).bytes;
        if(offset>std::numeric_limits<uint32_t>::max()-bytes)throw std::invalid_argument("Native input-table offset overflow");
        shader->inputs[reg]={int(stream),offset,type};
        shader->stream_stride[stream]=std::max(shader->stream_stride[stream],offset+bytes);
    }
    if(!CaptureVertexLayout(*shader,true,true))throw std::invalid_argument("Unsupported native input table");
    return shader;
}
inline void RequireVertexInputProducer5849(std::span<const uint8_t>code,uint32_t record){
    auto reject=[](){throw std::invalid_argument("Unsupported native input-table producer metadata");};
    if(code.size()<0x24||record<0x10000||(record&3)||uint64_t(record)+0x114>UINT32_MAX)reject();
    constexpr std::pair<unsigned,uint8_t>fixed[]={{0,0x53},{1,0x56},{2,0x8b},{3,0xf1},
        {4,0x85},{5,0xf6},{6,0x8b},{7,0xd8},{8,0x74},{9,0x1e},{10,0x57},{11,0xb8},
        {16,0xb9},{17,0x40},{18,0},{19,0},{20,0},{21,0xbf},{26,0x83},{27,0xc8},{28,1},
        {29,0xf3},{30,0xa5},{31,0xe8}};
    for(auto [at,value]:fixed)if(code[at]!=value)reject();
    uint32_t base,destination;std::memcpy(&base,code.data()+12,4);std::memcpy(&destination,code.data()+22,4);
    if(base!=record||destination!=record+0x14)reject();
}
}
