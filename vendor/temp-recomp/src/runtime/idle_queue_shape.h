// Recognize an event-polled worker's empty, guarded intrusive queue arm.
// Code/import addresses and owner fields come from the immutable input image.
#pragma once
#include "queue_poll_shape.h"
namespace temp_recomp {
struct IdleQueueShape { uint32_t critical=0,head=0,running=0,event=0; };
inline bool IdleQueueHash(std::span<const uint8_t>b,std::initializer_list<size_t>wide,
                          std::initializer_list<size_t>small,uint64_t expected){
    uint64_t h=14695981039346656037ull;
    for(size_t i=0;i<b.size();++i){bool mask=false;for(auto at:wide)mask|=i>=at&&i<at+4;
        for(auto at:small)mask|=i==at;h=(h^(mask?0:b[i]))*1099511628211ull;}
    return h==expected;
}
template<class Reader>std::optional<IdleQueueShape>RecognizeIdleQueue(uint32_t return_pc,Reader&r){
    if(return_pc<168)return {};
    const uint32_t start=return_pc-168;const auto b=r.Code(start,194);
    if(b.size()!=194||!IdleQueueHash(b,{21,42,61,70,79,90,106,122,138,164,186},
        {39,57,116,134,160,178},0x64bc7b2c55bbdd9dull))return {};
    if(!r.Import(QueuePollWord(b,61),277)||!r.Import(QueuePollWord(b,138),294)||
       !r.Import(QueuePollWord(b,164),294))return {};
    const uint32_t critical=b[57],head=QueuePollWord(b,70),running=QueuePollWord(b,21),event=b[39];
    // Signed-byte ADD offsets must be positive. Queue and status fields cannot
    // alias the critical-section header or each other.
    if(critical<28||critical>=128||(critical&3)||b[134]!=critical||b[160]!=critical||
       head!=QueuePollWord(b,79)||head!=QueuePollWord(b,90)||head<critical+28||head>65536||(head&3)||
       running<critical+28||running>65536||(running&3)||running==head||running==head+4||
       event>=128||(event&3)||event+4>critical)return {};
    const uint32_t wait=start+46+QueuePollWord(b,42);const auto w=r.Code(wait,18);
    if(w.size()!=18||!QueuePollHash(w,{11},0x093ecd9de440160dull))return {};
    const uint32_t wait_ex=wait+15+QueuePollWord(w,11);const auto ex=r.Code(wait_ex,68);
    if(ex.size()!=68||!QueuePollHash(ex,{14,31,56},0xa20acb085c920811ull)||
       !r.Import(QueuePollWord(ex,31),234))return {};
    const uint32_t timeout=wait_ex+18+QueuePollWord(ex,14);const auto t=r.Code(timeout,46);
    if(t.size()!=46||!QueuePollHash(t,{},0xe4f22a72c1a826cdull))return {};
    return IdleQueueShape{critical,head,running,event};
}
} // namespace temp_recomp
