#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include "inline_constant_cursor.h"
namespace xdk {
// A complete constant-only command body. The verified return-link word is NOT
// part of this extent. This is layout metadata, not ownership or lifetime proof.
struct InlineConstantBufferPlan {
    struct Span {uint16_t word_offset,words;uint32_t header;};
    std::array<Span,InlineConstantCursor::Slots> spans{}; // Only [0,count) describes payload.
    uint16_t count=0,first=0,vectors=0;
    uint32_t source_words=0;
    static constexpr uint32_t MaxWords=2+InlineConstantCursor::Slots*5;
};
// Caller must first prove the entire borrowed extent is ordinary mapped RAM,
// stable for this operation, and disjoint from pending GPU output writes.
// Read accesses only selector/header words. No payload,allocation,state update,
// native submission,source write or retained pointer is performed here.
template<class Read>
std::optional<InlineConstantBufferPlan> ReadInlineConstantBuffer(uint32_t words,Read&&read){
    if(words<7||words>InlineConstantBufferPlan::MaxWords)return {};
    if(read(0)!=0x41ea4)return {};
    const uint32_t first=read(1);
    if(first>=InlineConstantCursor::Slots)return {};
    InlineConstantBufferPlan plan;plan.first=uint16_t(first);plan.source_words=words;
    uint32_t at=2,vectors=0;
    while(at<words){
        const uint32_t head=read(at),method=head&0x1ffcu,count=head>>18;
        if(method<0xb80||method>=0xc00||(method&15)||!count||(count&3)||
           head!=((count<<18)|method)||count>(0xc00-method)/4||count>words-at-1||
           count/4>InlineConstantCursor::Slots-first-vectors||plan.count>=plan.spans.size())return {};
        plan.spans[plan.count++]={uint16_t(at+1),uint16_t(count),head};
        vectors+=count/4;at+=1+count;
    }
    if(!plan.count)return {};
    plan.vectors=uint16_t(vectors);return plan;
}
} // namespace xdk
