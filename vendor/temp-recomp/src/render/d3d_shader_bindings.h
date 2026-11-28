// Compiled-bytecode requirements of the native t0..t3/s0..s3 tables.
#pragma once
#include "d3d_constant_reads.h"
#include <cstdlib>
#include <stdexcept>
namespace temp_recomp {
inline bool ElideUnusedTextureTables(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_UNUSED_TEXTURE_TABLES");
        if(!v||!std::strcmp(v,"1"))return true;if(!std::strcmp(v,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_UNUSED_TEXTURE_TABLES must be0or1");}();return enabled;
}
// Unknown/stripped metadata retains all required work. Byte-address vertex
// input at t4 has its own root SRV and is independent of texture tables.
inline bool UsesNativeTextureTables(const DxbcReflection& reflection,bool vertex){
    if(!reflection)return true;
    for(uint32_t n=0;n<reflection.BindingCount();++n){D3D11_SHADER_INPUT_BIND_DESC binding{};
        if(FAILED(reflection->GetResourceBindingDesc(n,&binding))||!binding.BindCount)return true;
        if(binding.Type==D3D_SIT_CBUFFER&&binding.BindCount==1)continue;
        if(vertex&&binding.Type==D3D_SIT_BYTEADDRESS&&binding.BindPoint==4&&binding.BindCount==1)continue;
        return true;
    }
    return false;
}
inline bool UsesNativeTextureTables(const void* code, size_t size, bool vertex) {
    return UsesNativeTextureTables(DxbcReflection(code, size), vertex);
}
} // namespace temp_recomp
