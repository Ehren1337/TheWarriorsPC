// Automatic single-entry conditional graphics-preparation region discovery.
#pragma once
#include "bounded_preparation_effects.h"
#include "uniform_leaf_effects.h"
namespace temp_recomp {
struct UniformPreparationEffects {uint32_t owner;BoundedPreparationEffects effects;};
inline std::vector<UniformPreparationEffects>FindUniformPreparationEffects(const Analysis&a){
    auto sites=FindUniformStackCalls(a);std::set<uint32_t>owners;for(auto s:sites)owners.insert(s.caller);
    auto writer=a.cfg.symbols.find("TEMP_InlineVertexConstantWriter");if(writer==a.cfg.symbols.end()||sites.empty())return {};
    auto leaf_proofs=FindUniformLeafEffects(a);std::vector<PreparationLeaf>leaves;
    for(const auto&p:leaf_proofs)leaves.push_back({p.entry,&p.effects});
    std::multimap<uint32_t,uint32_t>incoming;
    for(const auto&[at,in]:a.insns_)if(in.flow==Flow::Jcc||in.flow==Flow::Jmp||in.flow==Flow::Call)incoming.emplace(in.target,at);
    for(const auto&[at,jt]:a.jump_tables)for(auto to:jt.targets)incoming.emplace(to,at);
    for(const auto&[at,h]:a.cfg.hooks)for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret)incoming.emplace(exit->to,at);
    std::vector<UniformPreparationEffects>result;std::set<std::pair<uint32_t,uint32_t>>seen;
    auto attempt=[&](uint32_t owner,uint32_t begin,uint32_t end){
        if(end<=begin||end-begin>4096||!seen.emplace(begin,end).second)return;
        bool conflict=false;
        for(auto entry:a.functions)if(entry>begin&&entry<end)conflict=true;
        for(auto entry:a.continuations)if(entry>=begin&&entry<end)conflict=true;
        for(const auto&[entry,h]:a.cfg.hooks)if(entry>=begin&&entry<end)conflict=true;
        for(auto p=incoming.upper_bound(begin);p!=incoming.end()&&p->first<end;++p)if(p->second<begin||p->second>=end)conflict=true;
        if(conflict)return;
        auto offset=a.img.Offset(begin);const auto*section=a.img.SectionAt(begin);
        if(offset<0||!section||uint64_t(end)>uint64_t(section->va)+section->rsize||uint64_t(offset)+end-begin>a.img.file.size())return;
        auto proof=AnalyzeBoundedPreparationEffects(std::span(a.img.file.data()+offset,end-begin),begin,writer->second,leaves);
        if(!proof||proof->uploads.size()<2)return;
        bool covered=true;auto body=a.Body(owner);
        for(auto pc:proof->memory.instruction_offsets){const uint32_t va=begin+pc;auto known=a.InsnAt(va);ZydisDecodedInstruction decoded;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if(!known||!std::binary_search(body.begin(),body.end(),va)||!a.Decode(va,decoded,ops)||known->len!=decoded.length)covered=false;}
        if(covered)result.push_back({owner,std::move(*proof)});
    };
    // Keep full bounded conditional/loop regions;then consider straight-line
    // join blocks and suffixes after opaque calls. An opaque call stays outside
    // its native scope. Foreign/interior entries remain rejection barriers.
    for(auto owner:owners)for(auto at:a.Body(owner)){
        auto in=a.InsnAt(at);if(!in||in->flow!=Flow::Jcc)continue;
        attempt(owner,at+in->len,in->target);if(result.size()>=64)return result;
    }
    std::set<uint32_t>pure_calls{writer->second};for(auto leaf:leaves)pure_calls.insert(leaf.entry);
    for(auto owner:owners){auto body=a.Body(owner);if(body.empty())continue;
        std::set<uint32_t>labels{body.front()},starts{body.front()},stops;
        const auto*last=a.InsnAt(body.back());if(!last)continue;const uint32_t limit=body.back()+last->len;
        for(auto at:body){auto in=a.InsnAt(at);if(!in)continue;const auto next=at+in->len;
            if(in->flow==Flow::Jcc||in->flow==Flow::Jmp){labels.insert(in->target);labels.insert(next);stops.insert(at);}
            else if(in->flow==Flow::Call){starts.insert(next);if(!pure_calls.count(in->target))stops.insert(at);}
            else if(in->flow!=Flow::Normal){stops.insert(at);labels.insert(next);}
        }
        starts.insert(labels.begin(),labels.end());
        for(auto begin:starts){if(!std::binary_search(body.begin(),body.end(),begin))continue;
            uint32_t end=limit;if(auto p=labels.upper_bound(begin);p!=labels.end())end=std::min(end,*p);
            if(auto p=stops.lower_bound(begin);p!=stops.end())end=std::min(end,*p);
            attempt(owner,begin,end);if(result.size()>=64)return result;
        }
    }
    return result;
}
} // namespace temp_recomp
