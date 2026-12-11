#pragma once
#include "xdk/shader_record_3925.h"
#include "xdk/shader_record_5849.h"

namespace xdk {
inline ShaderCpuRecord BuildShaderRecord(uint32_t version,std::span<const uint32_t> decl,
    std::span<const uint32_t> program,uint32_t type,bool has_function,uint32_t usage) {
    if(version==5849||version==4134)return BuildShaderRecord5849(decl,program,type,has_function,usage);
    if(version==3925)return BuildShaderRecord3925(decl,program,type,has_function,usage);
    throw std::invalid_argument("Native shader record layout is unsupported");
}
inline size_t ShaderInputRecordOffset(uint32_t version,unsigned reg,bool has_function) {
    if(reg>=16)throw std::out_of_range("Native shader input register");
    if(version==5849||version==4134)return 0x14+reg*16;
    if(version==3925)return 0x28+(!has_function&&reg>=9&&reg<=12?reg+7:reg)*16;
    throw std::invalid_argument("Native shader input record layout is unsupported");
}
}
