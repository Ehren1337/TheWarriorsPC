// Packed native vertex fetch. Source-independent formats; no guest handles.
#pragma once
#include "input.h"
#include "../vertex_layout.h"
#include <array>
#include <utility>
#include <span>
#include <algorithm>
#include <emmintrin.h>
#include <cstring>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
namespace temp_recomp {
// Every byte of one row must belong to exactly one declared field. This is
// never permission to read padding,overlap or missing attributes.
inline bool CompletePackedVertexRow(std::span<const std::pair<uint32_t,uint32_t>>fields,uint32_t stride){
    if(fields.size()<2||fields.size()>16||!(stride&3))return false;
    std::array<std::pair<uint32_t,uint32_t>,16>ordered{};std::copy(fields.begin(),fields.end(),ordered.begin());
    std::sort(ordered.begin(),ordered.begin()+fields.size());uint32_t end=0;
    for(size_t n=0;n<fields.size();++n){const auto[offset,bytes]=ordered[n];if(!bytes||offset!=end||bytes>stride-end)return false;end+=bytes;}
    return end==stride;
}

inline uint32_t NativeVertexFetchExtent(gpu::VertexFormat format,uint32_t offset,uint32_t stride,uint32_t vertices,uint32_t available){
    const auto storage=gpu::StorageOf(format);
    if(!storage.bytes||!vertices)throw std::invalid_argument("Packed vertex fetch requires a concrete field and vertices");
    const uint64_t end=uint64_t(vertices-1)*stride+offset+storage.bytes;
    if(end>available||end>UINT32_MAX-3u)throw std::invalid_argument("Packed vertex fetch exceeds its immutable byte owner");
    return uint32_t(end);
}
// All indices are read only after the enclosing immutable record's byte budget
// and pointer/extent checks. Integer SIMD preserves the scalar FP environment.
inline bool NativeVertexIndicesWithinBounds(const void*source,uint32_t count,bool short_indices,int32_t base,uint32_t vertices){
    if(!count)return true;if(!source||!vertices)return false;
    const int64_t lower=std::max<int64_t>(0,-int64_t(base));
    const int64_t upper=std::min<int64_t>(short_indices?65535ll:4294967295ll,int64_t(vertices)-1-int64_t(base));
    if(lower>upper)return false;
    const auto*bytes=static_cast<const uint8_t*>(source);uint32_t i=0;
    if(short_indices){
        if(lower==0&&upper==65535)return true;
        const auto bias=_mm_set1_epi16(short(0x8000u));
        const auto low=_mm_set1_epi16(short(uint32_t(lower)^0x8000u));
        const auto high=_mm_set1_epi16(short(uint32_t(upper)^0x8000u));
        for(;count-i>=8;i+=8){const auto values=_mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes+size_t(i)*2)),bias);if(_mm_movemask_epi8(_mm_or_si128(_mm_cmpgt_epi16(low,values),_mm_cmpgt_epi16(values,high))))return false;}
        for(;i<count;++i){uint16_t value;std::memcpy(&value,bytes+size_t(i)*2,2);if(value<lower||value>upper)return false;}
    }else{
        const auto bias=_mm_set1_epi32(int32_t(0x80000000u));
        const auto low=_mm_set1_epi32(int32_t(uint32_t(lower)^0x80000000u));
        const auto high=_mm_set1_epi32(int32_t(uint32_t(upper)^0x80000000u));
        for(;count-i>=4;i+=4){const auto values=_mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes+size_t(i)*4)),bias);if(_mm_movemask_epi8(_mm_or_si128(_mm_cmpgt_epi32(low,values),_mm_cmpgt_epi32(values,high))))return false;}
        for(;i<count;++i){uint32_t value;std::memcpy(&value,bytes+size_t(i)*4,4);if(value<lower||value>upper)return false;}
    }
    return true;
}
inline void ValidateNativeVertexFetch(const gpu::Assembled&mesh){
    if(!mesh.native_fetch)return;
    if(mesh.decode||!mesh.vertices.empty()||!mesh.regs||!mesh.vertex_count||!mesh.buffer_count||mesh.buffer_count>16)throw std::invalid_argument("Invalid packed native vertex shape");
    for(unsigned r=0;r<16;++r)if(mesh.regs>>r&1){const auto&e=mesh.elements[r];if(e.buffer>=mesh.buffer_count||!mesh.buffers[e.buffer].src)throw std::invalid_argument("Packed vertex owner missing");const auto&v=mesh.buffers[e.buffer];NativeVertexFetchExtent(gpu::VertexFormat(e.format),e.offset,v.stride,mesh.vertex_count,v.bytes);}
    if(mesh.index_count){if(!mesh.index_src)throw std::invalid_argument("Packed vertex indices missing");if(!NativeVertexIndicesWithinBounds(mesh.index_src,mesh.index_count,mesh.index16,mesh.base_vertex,mesh.vertex_count))throw std::invalid_argument("Packed vertex index exceeds byte owners");}
    else if(!mesh.draw_count||mesh.draw_count>mesh.vertex_count)throw std::invalid_argument("Packed vertex draw exceeds byte owners");
}
inline std::string NativeVertexFetchHlsl(){return R"(
ByteAddressBuffer temp_vertex_bytes : register(t4);
cbuffer TempVertexFetch : register(b2) { uint4 temp_vertex_elements[16]; };
uint temp_vbyte(uint at) { return (temp_vertex_bytes.Load(at & ~3u) >> ((at & 3u)*8u)) & 255u; }
uint temp_vshort(uint at) { return temp_vbyte(at) | (temp_vbyte(at+1u)<<8u); }
int temp_vsint(uint at) { return (int)(temp_vshort(at)<<16u)>>16; }
uint temp_vword(uint at) {
    uint shift=(at&3u)*8u;
    uint lo=temp_vertex_bytes.Load(at&~3u);
    if(!shift)return lo;
    return (lo>>shift)|(temp_vertex_bytes.Load((at&~3u)+4u)<<(32u-shift));
}
// Exact round-to-nearest binary32 n/(2^bits-1),using 32-bit integers.
// The normalized 24-bit numerator A satisfies A*2^bits=A*D+A.
// This avoids shader reciprocal contraction and supports byte/short normals.
float temp_vratio(uint n,uint bits) {
    uint divisor=(1u<<bits)-1u;
    if(!n)return 0.0f;
    if(n>=divisor)return 1.0f;
    uint k=firstbithigh(n),a=n<<(23u-k);
    uint quotient=a/divisor,remainder=a-quotient*divisor;
    uint mantissa=a+quotient+(remainder>=(1u<<(bits-1u))?1u:0u);
    return asfloat(((k+127u-bits)<<23u)|(mantissa-0x800000u));
}
float temp_vunorm8(uint n) { return temp_vratio(n,8u); }
float temp_vsnorm(int n,uint bits) {
    uint sign=n<0?0x80000000u:0u;
    uint magnitude=n<0?(uint)-n:(uint)n;
    return asfloat(asuint(temp_vratio(magnitude,bits))|sign);
}
float4 temp_vfetch(uint vertex,uint4 description,uint format) {
    uint at=description.x+vertex*description.y;
    float4 value=float4(0,0,0,1);
    if(format>=1u&&format<=4u){
        value.x=asfloat(temp_vword(at));
        if(format>=2u)value.y=asfloat(temp_vword(at+4u));
        if(format>=3u)value.z=asfloat(temp_vword(at+8u));
        if(format==4u)value.w=asfloat(temp_vword(at+12u));
    }else if(format==5u){
        value=float4(asfloat(temp_vword(at)),asfloat(temp_vword(at+4u)),0,asfloat(temp_vword(at+8u)));
    }else if(format==6u){
        value=float4(temp_vunorm8(temp_vbyte(at+2u)),temp_vunorm8(temp_vbyte(at+1u)),temp_vunorm8(temp_vbyte(at)),temp_vunorm8(temp_vbyte(at+3u)));
    }else if(format>=7u&&format<=10u){
        uint count=format-6u;
        value.x=temp_vsnorm(temp_vsint(at),15u);
        if(count>=2u)value.y=temp_vsnorm(temp_vsint(at+2u),15u);
        if(count>=3u)value.z=temp_vsnorm(temp_vsint(at+4u),15u);
        if(count==4u)value.w=temp_vsnorm(temp_vsint(at+6u),15u);
    }else if(format>=11u&&format<=14u){
        uint count=format-10u;
        value.x=temp_vunorm8(temp_vbyte(at));
        if(count>=2u)value.y=temp_vunorm8(temp_vbyte(at+1u));
        if(count>=3u)value.z=temp_vunorm8(temp_vbyte(at+2u));
        if(count==4u)value.w=temp_vunorm8(temp_vbyte(at+3u));
    }else if(format>=15u&&format<=18u){
        uint count=format-14u;
        value.x=(float)temp_vsint(at);
        if(count>=2u)value.y=(float)temp_vsint(at+2u);
        if(count>=3u)value.z=(float)temp_vsint(at+4u);
        if(count==4u)value.w=(float)temp_vsint(at+6u);
    }else if(format==19u){
        uint q=temp_vword(at);
        value.xyz=float3(temp_vsnorm((int)(q<<21u)>>21,10u),temp_vsnorm((int)(q<<10u)>>21,10u),temp_vsnorm((int)q>>22,9u));
    }
    return value;
}
)";}
inline std::string WrapNativeVertexFetchHlsl(std::string source,uint16_t regs,const std::array<gpu::VertexFormat,16>&formats){
    const std::string entry="VOut main(VIn i) {";
    const auto at=source.find(entry);
    if(!regs||at==std::string::npos||source.find(entry,at+entry.size())!=std::string::npos)
        throw std::invalid_argument("Packed vertex fetch needs one semantic-input vertex entry");
    source.replace(at,entry.size(),"VOut temp_vertex_main(VIn i) {");
    std::string wrapper="\nVOut main(uint vertex : SV_VertexID) {\n    VIn i;\n";
    const auto input_begin=source.find("struct VIn {");
    const auto input_end=source.find("};",input_begin);
    if(input_begin==std::string::npos||input_end==std::string::npos)throw std::invalid_argument("Packed vertex input declaration missing");
    const auto inputs=source.substr(input_begin,input_end-input_begin);
    for(unsigned r=0;r<16;++r)if((regs&(1u<<r))&&inputs.find("float4 v"+std::to_string(r)+" :")!=std::string::npos){
        if(!gpu::StorageOf(formats[r]).bytes)throw std::invalid_argument("Packed vertex fetch has an absent format");
        wrapper+="    i.v"+std::to_string(r)+"=temp_vfetch(vertex+temp_vertex_elements["+std::to_string(r)+"].z,temp_vertex_elements["+std::to_string(r)+"],"+std::to_string(unsigned(formats[r]))+"u);\n";
    }
    return NativeVertexFetchHlsl()+source+wrapper+"    return temp_vertex_main(i);\n}\n";
}
} // namespace temp_recomp
