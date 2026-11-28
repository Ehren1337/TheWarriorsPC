// Automatic helper discovery from callers of proven stack constant uploads.
// No generated-code replacement, hardcoded game addresses or runtime binding.
#pragma once
#include "bounded_leaf_effects.h"
#include "uniform_stack_calls.h"
namespace temp_recomp {
struct UniformLeafUse{uint32_t owner,call;};
struct UniformLeafEffects{uint32_t entry,code_bytes;BoundedLeafEffects effects;std::vector<UniformLeafUse>uses;};
inline std::vector<UniformLeafEffects>FindUniformLeafEffects(const Analysis&a){
    auto sites=FindUniformStackCalls(a);std::set<uint32_t>owners;
    for(const auto&s:sites)owners.insert(s.caller);
    auto writer=a.cfg.symbols.find("TEMP_InlineVertexConstantWriter");if(writer==a.cfg.symbols.end())return {};
    std::map<uint32_t,std::vector<UniformLeafUse>>uses;
    for(auto owner:owners)for(auto at:a.Body(owner))if(auto in=a.InsnAt(at);in&&in->flow==Flow::Call&&in->target!=writer->second)
        uses[in->target].push_back({owner,at});
    // Explicit foreign entries make enclosing ownership/control boundaries
    // ambiguous. Internal fixed-loop edges remain part of the proven helper.
    std::multimap<uint32_t,uint32_t>incoming;
    for(const auto&[at,in]:a.insns_)if(in.flow==Flow::Jcc||in.flow==Flow::Jmp||in.flow==Flow::Call)incoming.emplace(in.target,at);
    for(const auto&[at,jt]:a.jump_tables)for(auto to:jt.targets)incoming.emplace(to,at);
    for(const auto&[at,h]:a.cfg.hooks)for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret)incoming.emplace(exit->to,at);
    std::vector<UniformLeafEffects>result;
    for(const auto&[entry,callers]:uses){
        if(!a.functions.count(entry)||a.cfg.trace.count(entry))continue;
        bool named=false;for(const auto&[name,at]:a.cfg.symbols)if(at==entry)named=true;
        // Named host replacements are not certified by their original bytes.
        if(named)continue;
        auto body=a.Body(entry);if(body.empty()||body.front()!=entry||body.size()>256)continue;
        auto last=a.InsnAt(body.back());if(!last)continue;const uint64_t end=uint64_t(body.back())+last->len;
        if(end<=entry||end-entry>4096)continue;
        bool conflict=false;
        for(auto at:a.functions)if(at>entry&&at<end)conflict=true;
        for(auto at:a.continuations)if(at>=entry&&at<end)conflict=true;
        for(const auto&[at,h]:a.cfg.hooks)if(at>=entry&&at<end)conflict=true;
        for(auto p=incoming.upper_bound(entry);p!=incoming.end()&&p->first<end;++p)if(p->second<entry||p->second>=end)conflict=true;
        if(conflict)continue;
        auto offset=a.img.Offset(entry);const auto*section=a.img.SectionAt(entry);
        if(offset<0||!section||end>uint64_t(section->va)+section->rsize||uint64_t(offset)+end-entry>a.img.file.size())continue;
        auto proof=AnalyzeBoundedLeafEffects(std::span(a.img.file.data()+offset,size_t(end-entry)),true);if(!proof)continue;
        bool covered=true;
        for(auto at:proof->instruction_offsets){auto in=a.InsnAt(entry+at);ZydisDecodedInstruction decoded;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if(!in||!std::binary_search(body.begin(),body.end(),entry+at)||!a.Decode(entry+at,decoded,ops)||in->len!=decoded.length)covered=false;}
        if(covered)result.push_back({entry,uint32_t(end-entry),std::move(*proof),callers});
    }
    return result;
}
} // namespace temp_recomp
