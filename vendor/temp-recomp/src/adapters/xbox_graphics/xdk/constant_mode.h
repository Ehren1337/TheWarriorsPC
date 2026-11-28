// XDK 5849 metadata and CPU-side constant-mode state. No GPU command output.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
namespace xdk {
struct ConstantModeMetadata {uint32_t mode_offset,defaults_address;};
inline uint32_t ConstantModeRoutineBytes5849(std::span<const uint8_t>code){
    const bool reg=code.size()>=0x0c&&code[0]==0xa8&&code[1]==0x10&&code[9]==0x8b&&code[10]==0x4b;
    // The reviewed register-input body retaining the dirty flags has a two-argument
    // refill call. Its constant count and table move nine bytes later.
    if(reg&&code.size()>=0x30&&code[0x2e]==0x8b&&code[0x2f]==0x15)return 0x7a;
    return reg?0x71:0x70;
}
inline ConstantModeMetadata ReadConstantMode5849(std::span<const uint8_t>code,uint32_t device_bytes,uint32_t flags_offset){
    auto reject=[]()->ConstantModeMetadata{throw std::invalid_argument("Unsupported native constant-mode metadata");};
    const auto bytes=ConstantModeRoutineBytes5849(code);
    const bool reg=bytes!=0x70,wide=bytes==0x7a;
    const unsigned flags_read=reg?9:0x0d,flags_write=reg?0x1f:0x23,mode_write=reg?0x22:0x26;
    const unsigned count_load=wide?0x70:(reg?0x67:0x66),table_load=wide?0x75:(reg?0x6c:0x6b);
    if(code.size()<ConstantModeRoutineBytes5849(code)||flags_offset>255||code[flags_read]!=0x8b||code[flags_read+1]!=0x4b||code[flags_read+2]!=flags_offset||
       code[flags_write]!=0x89||code[flags_write+1]!=0x4b||code[flags_write+2]!=flags_offset||code[mode_write]!=0x89||code[mode_write+1]!=0x83||
       code[count_load]!=0xb9||code[table_load]!=0xbe)return reject();
    if(wide&&(code[0x28]!=0x0f||code[0x29]!=0x85||
       code[0x34]!=0x8b||code[0x35]!=0x03||code[0x36]!=0x8b||code[0x37]!=0x4b||code[0x38]!=0x04||
       code[0x39]!=0x81||code[0x3a]!=0xca||code[0x3b]!=0x00||code[0x3c]!=0x16||code[0x3d]!=0x00||code[0x3e]!=0x00||
       code[0x3f]!=0x3b||code[0x40]!=0xc1||code[0x41]!=0x89||code[0x42]!=0x15||
       std::memcmp(code.data()+0x30,code.data()+0x43,4)))return reject();
    uint32_t mode,count,table;std::memcpy(&mode,code.data()+mode_write+2,4);std::memcpy(&count,code.data()+count_load+1,4);std::memcpy(&table,code.data()+table_load+1,4);
    if(count!=12||(mode&3)||device_bytes<4||mode>device_bytes-4||flags_offset>device_bytes-4||mode==flags_offset||
       (table&3)||table<0x10000||uint64_t(table)+48>UINT32_MAX)return reject();
    return{mode,table};
}
struct ConstantModeUpdate {uint32_t flags,mode,dirty;bool owns_reserved,reset_defaults;};
constexpr ConstantModeUpdate PlanConstantMode(uint32_t requested,uint32_t flags,uint32_t dirty){
    const bool owns=(requested&0x10)!=0;const uint32_t mode=requested&~0x10u;
    return{(flags&~0x200u)|(owns?0x200u:0),mode,dirty|(mode?0u:0x1600u),owns,mode==0};
}
struct ConstantModeSource {ConstantModeMetadata metadata;std::array<std::array<uint32_t,4>,3>defaults{};};
} // namespace xdk
