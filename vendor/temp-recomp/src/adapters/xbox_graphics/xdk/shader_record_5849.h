#pragma once
// XDK 5849 CPU shader records. These bytes support source-library getters and
// CPU mirrors;native rendering never submits or decodes this prepared stream.
#include "gpu/state.h"
#include "xdk/shader_cpu_record.h"
#include <algorithm>
#include <span>
#include <stdexcept>

namespace xdk {
// Preserve only the fields this library's fixed-format updater changes.
template<class Read,class Write>void UpdateFvfRecord5849(uint32_t fvf,Read&&read,Write&&write){
    const unsigned textures=(fvf>>8)&15;if(textures>4)throw std::invalid_argument("Fixed vertex format exceeds native texture inputs");
    write(4,0);write(0x10,0);for(unsigned r=0;r<16;++r)write(0x1c+r*16,2);
    unsigned offset=0,position=fvf&14;
    if(position==4){write(4,2);write(0x1c,0x42);offset=16;}
    else if(position){write(0x1c,0x32);offset=12;if(position>=6){unsigned weights=(position-6)/2+1;write(0x28,12);write(0x2c,(weights<<4)|2);offset+=weights*4;}}
    if(fvf&0x10){write(0x38,offset);write(0x3c,0x32);offset+=12;}
    if(fvf&0x40){write(4,read(4)|0x400);write(0x48,offset);write(0x4c,0x40);offset+=4;}
    if(fvf&0x80){write(4,read(4)|0x800);write(0x58,offset);write(0x5c,0x40);offset+=4;}
    constexpr unsigned widths[]={2,3,4,1};
    for(unsigned t=0;t<textures;++t){unsigned width=widths[(fvf>>(16+t*2))&3];write(0xac+t*16,(width<<4)|2);write(0xa8+t*16,offset);offset+=width*4;write(0x10,read(0x10)|(width<<(t*8)));}
}
template<class Read>std::vector<uint32_t> ReadVertexDeclaration(Read&&read){
    std::vector<uint32_t>result;
    for(size_t n=0;n<1024;){
        const auto token=read(n++);result.push_back(token);
        if(token==0xffffffffu)return result;
        const size_t payload=(token>>29)==4?((token>>25)&15)*4:0;
        if(payload>1024-n)throw std::invalid_argument("Vertex declaration constant payload exceeds bound");
        for(size_t i=0;i<payload;++i)result.push_back(read(n++));
    }
    throw std::invalid_argument("Vertex declaration has no END within bound");
}
using ShaderRecord5849 = ShaderCpuRecord;
inline ShaderRecord5849 BuildShaderRecord5849(std::span<const uint32_t>decl,
    std::span<const uint32_t>program,uint32_t type,bool has_function,uint32_t usage){
    if(program.size()%4||program.size()>136*4)throw std::invalid_argument("Vertex program exceeds supported instruction slots");
    ShaderRecord5849 result;auto&out=result.words;out.resize(0x114/4);
    out[0]=1;out[1]=usage;for(unsigned i=0;i<16;++i)out[(0x1c+i*16)/4]=2;
    if(has_function){
        out[1]|=0x10;if(type!=0x2078)out[1]|=1;if(type==0x7378)out[1]|=8;
        out[2]=uint32_t(program.size()/4);
        size_t first=0;
        do{const size_t count=std::min<size_t>(32,program.size()-first);
            out.push_back(uint32_t(count<<18)|0xb00);out.insert(out.end(),program.begin()+first,program.begin()+first+count);first+=count;
        }while(first<program.size());
    }
    uint32_t stream=0,offset=0,last_reg=0xdeadbeef,cursor=0;bool ended=decl.empty();
    for(size_t n=0;n<decl.size();){
        const uint32_t token=decl[n++],kind=token>>29;if(token==0xffffffffu){ended=true;break;}
        if(kind==0)continue;
        if(kind==1){if(token&(1u<<28))throw std::invalid_argument("Native tessellator declarations are unsupported");stream=token&15;offset=0;continue;}
        if(kind==2){
            if(token&(1u<<28)){uint32_t count=(token>>16)&15;offset+=(token&(1u<<27))?count:count*4;continue;}
            const uint32_t reg=token&31,format=(token>>16)&255;if(reg>=16)throw std::invalid_argument("Vertex declaration register exceeds native inputs");
            auto at=(0x14+reg*16)/4;out[at]=stream;out[at+1]=offset;out[at+2]=format;
            const uint32_t count=(format>>4)&15,scalar=format&15;
            uint32_t size;
            switch(scalar){case 0:size=4;break;case 1:case 5:size=count*2;break;case 2:size=count*4;break;case 4:size=count;break;case 6:size=4;break;default:throw std::invalid_argument("Unsupported shader record vertex format");}
            offset+=size;
            if(!has_function){
                if(reg>=9&&reg<=12){uint32_t lanes=count==7?4:format==0x16?3:count;out[4]|=lanes<<((reg-9)*8);}
                if(reg==3)out[1]|=0x400;if(reg==4)out[1]|=0x800;if(reg==7)out[1]|=0x1000;if(reg==8)out[1]|=0x2000;
            }
            continue;
        }
        if(kind==4){
            const uint32_t reg=token&255,count=(token>>25)&15;
            if(count*4>decl.size()-n)throw std::invalid_argument("Truncated vertex declaration constants");
            if(reg!=last_reg+1){out.push_back(0x41ea4);out.push_back(reg);cursor=reg;}
            last_reg=reg;unsigned consumed=0;
            do{const unsigned vectors=std::min(8u,count-consumed);out.push_back((vectors<<20)|0xb80);
                for(unsigned v=0;v<vectors;++v){
                    if(cursor>=192)throw std::invalid_argument("Vertex declaration constants exceed supported range");
                    std::array<float,4>value;std::memcpy(value.data(),decl.data()+n+(consumed+v)*4,16);
                    result.constants.emplace_back(cursor++,value);
                }
                out.insert(out.end(),decl.begin()+n+consumed*4,decl.begin()+n+(consumed+vectors)*4);consumed+=vectors;
            }while(consumed<count);
            n+=count*4;continue;
        }
        throw std::invalid_argument("Native tessellator/extension shader declarations are unsupported");
    }
    if(!ended)throw std::invalid_argument("Vertex declaration has no END");
    out[3]=uint32_t(out.size()-0x114/4);out.push_back(0);return result;
}
}
