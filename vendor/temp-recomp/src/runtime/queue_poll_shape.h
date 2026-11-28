// Structural recognition of a guarded vector-drain loop and its OS wrappers.
// All code/import addresses come from the input image. No title addresses.
#pragma once
#include <array>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
namespace temp_recomp {
struct QueuePollShape {
    uint32_t sleep_return=0,kernel_return=0,critical_offset=0,begin_offset=0,end_offset=0,event_offset=0;
};
inline uint32_t QueuePollWord(std::span<const uint8_t> b,size_t i){
    return uint32_t(b[i])|uint32_t(b[i+1])<<8|uint32_t(b[i+2])<<16|uint32_t(b[i+3])<<24;
}
inline bool QueuePollHash(std::span<const uint8_t> b,std::initializer_list<size_t> reloc,uint64_t expected){
    uint64_t h=14695981039346656037ull;
    for(size_t i=0;i<b.size();++i){bool mask=false;for(auto p:reloc)mask|=i>=p&&i<p+4;h=(h^(mask?0:b[i]))*1099511628211ull;}
    return h==expected;
}
// Reader supplies immutable executable bytes and verified kernel-import ordinals.
template<class Reader> std::optional<QueuePollShape> RecognizeQueuePoll(uint32_t return_pc,Reader& r){
    if(return_pc<79)return {};
    const uint32_t start=return_pc-79;auto b=r.Code(start,92);
    if(b.size()!=92||!QueuePollHash(b,{4,14,23,34,44,62,68,75},0xc854eaedf0d9ea9eull))return {};
    if(!r.Import(QueuePollWord(b,4),277)||!r.Import(QueuePollWord(b,23),294))return {};
    const auto critical=QueuePollWord(b,14),begin=QueuePollWord(b,34),end=QueuePollWord(b,44),event=QueuePollWord(b,62);
    if((critical&3)||critical>65536||begin!=critical+32||end!=begin+4||event!=begin+12)return {};
    const uint32_t signal=start+72+QueuePollWord(b,68),sleep=return_pc+QueuePollWord(b,75);
    auto set=r.Code(signal,12);
    if(set.size()!=12||set[0]!=0x6a||set[1]!=0||set[2]!=0xff||set[3]!=0x74||set[4]!=0x24||set[5]!=8||set[6]!=0xff||set[7]!=0x15||!r.Import(QueuePollWord(set,8),225))return {};
    auto sw=r.Code(sleep,14);
    if(sw.size()!=14||!QueuePollHash(sw,{7},0xf3618caf7774db32ull))return {};
    const uint32_t sleep_ex=sleep+11+QueuePollWord(sw,7);auto ex=r.Code(sleep_ex,82);
    if(ex.size()!=82||!QueuePollHash(ex,{14,45},0x22f2f4f0115bf5a4ull)||!r.Import(QueuePollWord(ex,45),99))return {};
    return QueuePollShape{sleep+11,sleep_ex+49,critical,begin,end,event};
}
} // namespace temp_recomp
