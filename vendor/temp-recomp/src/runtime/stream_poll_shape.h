// Relocation-independent completion-loop recognition. Never skips guest work.
#pragma once
#include "queue_poll_shape.h"
namespace temp_recomp {
struct StreamPollShape {uint32_t sleep_return=0,kernel_return=0;};
template<class Reader> std::optional<StreamPollShape> RecognizeStreamPoll(uint32_t pc,Reader& r){
    if(pc<55)return {};
    const uint32_t start=pc-55;auto b=r.Code(start,93);
    if(b.size()!=93||!QueuePollHash(b,{6,20,38,51,60,74,87},0x1dd69a00c21f3522ull))return {};
    const auto target=[&](size_t at){return start+uint32_t(at)+4+QueuePollWord(b,at);};
    if(target(6)!=target(60)||target(6)!=target(87)||target(20)!=target(38)||target(20)!=target(74))return {};
    // The original probe takes the owner's critical section, then queries its
    // task wrapper. Verify that graph before deriving a notification key.
    const uint32_t probe=target(20);auto p=r.Code(probe,128);
    if(p.size()!=128||!QueuePollHash(p,{3,41,75,101},0xdb3a12270f394f33ull)||
        !r.Import(QueuePollWord(p,41),277)||!r.Import(QueuePollWord(p,101),294))return {};
    auto job=r.Code(probe+79+QueuePollWord(p,75),126);
    if(job.size()!=126||!QueuePollHash(job,{6},0x716e0ffa010e1160ull))return {};
    const uint32_t sleep=target(51);auto sw=r.Code(sleep,14);
    if(sw.size()!=14||!QueuePollHash(sw,{7},0xf3618caf7774db32ull))return {};
    const uint32_t ex=sleep+11+QueuePollWord(sw,7);auto e=r.Code(ex,82);
    if(e.size()!=82||!QueuePollHash(e,{14,45},0x22f2f4f0115bf5a4ull)||!r.Import(QueuePollWord(e,45),99))return {};
    return StreamPollShape{sleep+11,ex+49};
}
template<class Reader> bool RecognizeStreamPublication(uint32_t routine,Reader& r){
    // Three-argument callback: follow context+16, publish bytes/error, clear
    // ready word+16 last, return12. No calls, other stores or title addresses.
    auto b=r.Code(routine,31);
    return b.size()==31&&QueuePollHash(b,{},0x56f5abe4baffeb70ull);
}
} // namespace temp_recomp
