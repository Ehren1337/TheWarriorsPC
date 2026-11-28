// Diagnostic-only sites from the recompiler's decoded instruction graph.
// Header recognition is not a native replacement or full producer proof.
#pragma once
#include "analysis.h"
#include "inline_constant_headers.h"
#include <algorithm>
#include <map>
namespace temp_recomp {
struct ConstantHeaderTraceSite {uint32_t begin,end,words,word_shift;};
inline std::map<uint32_t,ConstantHeaderTraceSite> FindConstantHeaderTraceSites(const Analysis&a){
    std::set<uint32_t>entries=a.functions;entries.insert(a.continuations.begin(),a.continuations.end());
    for(const auto&[pc,in]:a.insns_)if(in.flow==Flow::Jcc||in.flow==Flow::Jmp||in.flow==Flow::Call)entries.insert(in.target);
    for(const auto&[pc,table]:a.jump_tables)entries.insert(table.targets.begin(),table.targets.end());
    for(const auto&[pc,hook]:a.cfg.hooks){entries.insert(pc);for(auto exit:{hook.on_true,hook.on_false})if(exit.set&&!exit.ret)entries.insert(exit.to);}
    ZydisDecoder decoder;ZydisDecoderInit(&decoder,ZYDIS_MACHINE_MODE_LEGACY_32,ZYDIS_STACK_WIDTH_32);
    std::map<uint32_t,ConstantHeaderTraceSite>result;
    for(const auto&[begin,in]:a.insns_){
        if(in.flow!=Flow::Normal)continue;
        const auto offset=a.img.Offset(begin);const auto*section=a.img.SectionAt(begin);
        if(offset<0||size_t(offset)>=a.img.file.size()||!section||uint64_t(begin)>=uint64_t(section->va)+section->rsize)continue;
        const auto bytes=std::min<uint64_t>({32,a.img.file.size()-size_t(offset),uint64_t(section->va)+section->rsize-begin});
        const auto match=RecognizeInlineConstantHeader(decoder,std::span(a.img.file.data()+offset,size_t(bytes)));
        if(!match)continue;const uint32_t end=begin+match->bytes;
        if(auto entry=entries.upper_bound(begin);entry!=entries.end()&&*entry<end)continue;
        bool covered=true;uint32_t pc=begin;
        for(;pc<end;){const auto*known=a.InsnAt(pc);if(!known||known->flow!=Flow::Normal||!known->len){covered=false;break;}pc+=known->len;}
        if(!covered||pc!=end)continue;
        auto hook=a.cfg.hooks.lower_bound(begin);if(hook!=a.cfg.hooks.end()&&hook->first<end)continue;
        result.emplace(begin+match->store_offset,ConstantHeaderTraceSite{begin,end,match->words,match->word_shift});
    }
    return result;
}
} // namespace temp_recomp
