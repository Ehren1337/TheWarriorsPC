// From the project's modified XboxXBERecomp vertex runtime. Existing terms apply.
// See the bundled vendor/licenses/XboxXBERecomp/LICENSE.
#pragma once

#include "vertex_layout.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace gpu {

// Native conversion consumes storage semantics, never a packed source type.
inline void ConvertVertexAttribute(VertexFormat type,const uint8_t* p,float* o){
    o[0]=o[1]=o[2]=0;o[3]=1;auto info=StorageOf(type);
    switch(info.storage){
        case VertexStorage::Float:std::memcpy(o,p,info.bytes);break;
        case VertexStorage::FloatXYW:{float q[3];std::memcpy(q,p,12);o[0]=q[0];o[1]=q[1];o[3]=q[2];break;}
        case VertexStorage::Bgra8Unorm:o[0]=p[2]/255.0f;o[1]=p[1]/255.0f;o[2]=p[0]/255.0f;o[3]=p[3]/255.0f;break;
        case VertexStorage::Snorm16:for(unsigned i=0;i<info.components;++i){int16_t q;std::memcpy(&q,p+i*2,2);o[i]=std::max(q/32767.0f,-1.0f);}break;
        case VertexStorage::Unorm8:for(unsigned i=0;i<info.components;++i)o[i]=p[i]/255.0f;break;
        case VertexStorage::Sint16:for(unsigned i=0;i<info.components;++i){int16_t q;std::memcpy(&q,p+i*2,2);o[i]=q;}break;
        case VertexStorage::Snorm111110:{uint32_t q;std::memcpy(&q,p,4);int32_t x=int32_t(q<<21)>>21,y=int32_t(q<<10)>>21,z=int32_t(q)>>22;o[0]=std::max(x/1023.0f,-1.0f);o[1]=std::max(y/1023.0f,-1.0f);o[2]=std::max(z/511.0f,-1.0f);break;}
        default:break;
    }
}

// Storage is selected once per attribute. Keep the original arithmetic and
// complete float4 defaults;constant widths avoid a decoder switch per vertex.
template<VertexFormat Format>inline void ConvertKnownVertexAttribute(const uint8_t*p,float*o){
    constexpr auto info=StorageOf(Format);o[0]=o[1]=o[2]=0;o[3]=1;
    if constexpr(info.storage==VertexStorage::Float)std::memcpy(o,p,info.bytes);
    else if constexpr(info.storage==VertexStorage::FloatXYW){float q[3];std::memcpy(q,p,12);o[0]=q[0];o[1]=q[1];o[3]=q[2];}
    else if constexpr(info.storage==VertexStorage::Bgra8Unorm){o[0]=p[2]/255.0f;o[1]=p[1]/255.0f;o[2]=p[0]/255.0f;o[3]=p[3]/255.0f;}
    else if constexpr(info.storage==VertexStorage::Snorm16)for(unsigned i=0;i<info.components;++i){int16_t q;std::memcpy(&q,p+i*2,2);o[i]=std::max(q/32767.0f,-1.0f);}
    else if constexpr(info.storage==VertexStorage::Unorm8)for(unsigned i=0;i<info.components;++i)o[i]=p[i]/255.0f;
    else if constexpr(info.storage==VertexStorage::Sint16)for(unsigned i=0;i<info.components;++i){int16_t q;std::memcpy(&q,p+i*2,2);o[i]=q;}
    else if constexpr(info.storage==VertexStorage::Snorm111110){uint32_t q;std::memcpy(&q,p,4);int32_t x=int32_t(q<<21)>>21,y=int32_t(q<<10)>>21,z=int32_t(q)>>22;o[0]=std::max(x/1023.0f,-1.0f);o[1]=std::max(y/1023.0f,-1.0f);o[2]=std::max(z/511.0f,-1.0f);}
}
template<class F>bool DispatchVertexConversion(VertexFormat format,F&&run){
#define NATIVE_CONVERSION_CASE(Name) case VertexFormat::Name:run.template operator()<VertexFormat::Name>();return true
    switch(format){
    NATIVE_CONVERSION_CASE(Float1);NATIVE_CONVERSION_CASE(Float2);NATIVE_CONVERSION_CASE(Float3);NATIVE_CONVERSION_CASE(Float4);NATIVE_CONVERSION_CASE(FloatXYW);NATIVE_CONVERSION_CASE(Bgra8Unorm);
    NATIVE_CONVERSION_CASE(Snorm16x1);NATIVE_CONVERSION_CASE(Snorm16x2);NATIVE_CONVERSION_CASE(Snorm16x3);NATIVE_CONVERSION_CASE(Snorm16x4);
    NATIVE_CONVERSION_CASE(Unorm8x1);NATIVE_CONVERSION_CASE(Unorm8x2);NATIVE_CONVERSION_CASE(Unorm8x3);NATIVE_CONVERSION_CASE(Unorm8x4);
    NATIVE_CONVERSION_CASE(Sint16x1);NATIVE_CONVERSION_CASE(Sint16x2);NATIVE_CONVERSION_CASE(Sint16x3);NATIVE_CONVERSION_CASE(Sint16x4);NATIVE_CONVERSION_CASE(Snorm111110);
    default:return false;
    }
#undef NATIVE_CONVERSION_CASE
}

} // namespace gpu
