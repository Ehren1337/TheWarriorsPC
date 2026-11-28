#pragma once
// Earlier CPU records have twenty input descriptors, different header offsets,
// fixed-function texture descriptors in slots 16..19 and a different program bit.
#include "xdk/shader_cpu_record.h"
#include <algorithm>
#include <cstring>
#include <span>
#include <stdexcept>

namespace xdk {
inline ShaderCpuRecord BuildShaderRecord3925(std::span<const uint32_t> decl,
    std::span<const uint32_t> program,uint32_t type,bool has_function,uint32_t usage) {
    if(program.size()%4 || program.size()>136*4 || (has_function&&program.empty()))
        throw std::invalid_argument("Older vertex program exceeds native instruction slots");
    ShaderCpuRecord result;
    auto& out=result.words;
    out.resize(0x168/4);
    out[0]=1;out[1]=usage;
    for(unsigned r=0;r<20;++r)out[(0x30+r*16)/4]=2;
    uint32_t stream=0,offset=0;
    bool ended=decl.empty();
    for(size_t n=0;n<decl.size();) {
        const uint32_t token=decl[n++],kind=token>>29;
        if(token==0xffffffffu){ended=true;break;}
        if(kind==0)continue;
        if(kind==1) {
            if(token&(1u<<28))throw std::invalid_argument("Older tessellator stream is unsupported");
            stream=token&15;offset=0;continue;
        }
        if(kind==2) {
            if(token&(1u<<28)) {
                const uint32_t count=(token>>16)&15;
                offset+=(token&(1u<<27))?count:count*4;continue;
            }
            const uint32_t reg=token&31,format=(token>>16)&255;
            if(reg>=16)throw std::invalid_argument("Older vertex register exceeds native inputs");
            const uint32_t slot=!has_function&&reg>=9&&reg<=12?reg+7:reg;
            const auto at=(0x28+slot*16)/4;
            out[at]=stream;out[at+1]=offset;out[at+2]=format;out[at+3]&=0xffffff00u;
            // These are the original two eight-byte format-width tables.
            constexpr unsigned counts[]={0,1,2,3,4,0,0,3};
            constexpr unsigned widths[]={1,2,4,0,1,2,4,0};
            const unsigned lanes=format>>4,scalar=format&15;
            if(lanes>=8||scalar>=8)
                throw std::invalid_argument("Older shader vertex format is unsupported");
            offset+=counts[lanes]*widths[scalar];
            if(!has_function) {
                if(reg>=9&&reg<=12) {
                    const uint32_t size=lanes==7?4:format==0x16?3:lanes;
                    ++out[3];out[(-12+reg*4)/4]=size;
                }
                if(reg==3)out[1]|=0x400;
                if(reg==4)out[1]|=0x800;
                if(reg==7)out[1]|=0x1000;
                if(reg==8)out[1]|=0x2000;
            }
            continue;
        }
        if(kind==4) {
            const size_t words=((token>>25)&15)*4;
            if(words>decl.size()-n)throw std::invalid_argument("Truncated older declaration constants");
            n+=words;continue;
        }
        throw std::invalid_argument("Older tessellator/extension declaration is unsupported");
    }
    if(!ended)throw std::invalid_argument("Older vertex declaration has no END");
    if(has_function) {
        out[1]|=4;
        if(type!=0x2078)out[1]|=1;
        if(type==0x7378)out[1]|=8;
        out[4]=uint32_t(program.size()/4);
        size_t first=0;
        do {
            const size_t count=std::min<size_t>(32,program.size()-first);
            out.push_back(uint32_t(count<<18)|0xb00);
            out.insert(out.end(),program.begin()+first,program.begin()+first+count);
            first+=count;
        }while(first<program.size());
    }
    uint32_t last=0xdeadbeef,cursor=0;
    for(size_t n=0;n<decl.size();) {
        const uint32_t token=decl[n++];
        if(token==0xffffffffu)break;
        if((token>>29)!=4)continue;
        const uint32_t reg=token&255,count=(token>>25)&15;
        if(reg!=last+1){out.push_back(0x41ea4);out.push_back(reg);cursor=reg;}
        last=reg;
        unsigned consumed=0;
        do {
            const unsigned vectors=std::min(8u,count-consumed);
            out.push_back((vectors<<20)|0xb80);
            for(unsigned v=0;v<vectors;++v) {
                if(cursor>=192)throw std::invalid_argument("Older constants exceed native range");
                std::array<float,4> value;
                std::memcpy(value.data(),decl.data()+n+(consumed+v)*4,16);
                result.constants.emplace_back(cursor++,value);
            }
            out.insert(out.end(),decl.begin()+n+consumed*4,decl.begin()+n+(consumed+vectors)*4);
            consumed+=vectors;
        }while(consumed<count);
        n+=count*4;
    }
    out[5]=uint32_t(out.size()-0x168/4);out.push_back(0);
    return result;
}
}
