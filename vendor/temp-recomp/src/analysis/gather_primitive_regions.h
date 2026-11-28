// Automatic discovery of the separately checked gather-body mode.
#pragma once
#include "gather_primitive_effects.h"
#include "primitive_loop_regions.h"
#include "primitive_leaf_effects.h"
namespace temp_recomp {
struct GatherPrimitiveRegion {uint32_t entry;GatherPrimitiveEffects effects;};
inline std::vector<GatherPrimitiveRegion> FindGatherPrimitiveEffects(const Analysis&a){
    auto begin=a.cfg.symbols.find("D3DDevice_Begin"),end=a.cfg.symbols.find("D3DDevice_End");
    if(begin==a.cfg.symbols.end()||end==a.cfg.symbols.end()||!begin->second||!end->second||begin->second==end->second)return {};
    for(const auto&[name,at]:a.cfg.symbols)if((at==begin->second&&name!="D3DDevice_Begin")||(at==end->second&&name!="D3DDevice_End"))return {};
    VertexAttributeGroups groups(a);std::vector<PrimitiveWriterTarget>writers;
    for(auto[entry,kind]:groups.Writers())writers.push_back({entry,kind});if(writers.empty())return {};
    const auto ordinary=FindPrimitiveLoopEffects(a);auto helpers=FindPrimitiveLeafEffects(a);std::vector<GatherPrimitiveLeaf>leaves;
    for(const auto&helper:helpers)leaves.push_back({helper.entry,&helper.effects});
    std::multimap<uint32_t,uint32_t>incoming;
    for(const auto&[at,in]:a.insns_)if(in.flow==Flow::Jcc||in.flow==Flow::Jmp||in.flow==Flow::Call)incoming.emplace(in.target,at);
    for(const auto&[at,table]:a.jump_tables)for(auto target:table.targets)incoming.emplace(target,at);
    for(const auto&[at,h]:a.cfg.hooks)for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret)incoming.emplace(exit->to,at);
    std::vector<GatherPrimitiveRegion>result;
    for(auto owner:a.functions){
        if(a.cfg.trace.count(owner)||std::any_of(ordinary.begin(),ordinary.end(),[&](const auto&r){return r.entry==owner;}))continue;
        const auto body=a.Body(owner);size_t bi=SIZE_MAX;unsigned begins=0,ends=0;uint32_t last=0;
        for(size_t n=0;n<body.size();++n){auto in=a.InsnAt(body[n]);if(!in)continue;
            if(in->flow==Flow::Call&&in->target==begin->second){++begins;bi=n;}
            if((in->flow==Flow::Call||in->flow==Flow::Jmp)&&in->target==end->second){++ends;last=body[n];}
        }
        if(begins!=1||ends!=1||!bi||bi==SIZE_MAX)continue;
        ZydisDecodedInstruction push;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if(!a.Decode(body[bi-1],push,ops)||push.mnemonic!=ZYDIS_MNEMONIC_PUSH||push.operand_width!=32||push.operand_count_visible!=1||
           ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||body[bi-1]+push.length!=body[bi]||ops[0].imm.value.u<1||ops[0].imm.value.u>10)continue;
        const uint32_t primitive=uint32_t(ops[0].imm.value.u);
        for(auto at:body){const auto*back=a.InsnAt(at);if(!back||back->flow!=Flow::Jcc||back->target>=at||back->target<=body[bi]||at>=last)continue;
            uint32_t first=back->target;auto loop=std::lower_bound(body.begin(),body.end(),first);
            if(loop!=body.begin()&&loop!=body.end()&&*loop==first){
                const auto previous=*std::prev(loop);const auto*jump=a.InsnAt(previous);const auto*load=a.InsnAt(first);
                if(jump&&load&&jump->flow==Flow::Jmp&&previous+jump->len==first&&jump->target==first+load->len)first=previous;
            }
            const uint64_t finish=uint64_t(at)+back->len;if(finish<=first||finish-first>4096)continue;
            bool blocked=false;
            for(auto entry:a.functions)if(entry>=first&&entry<finish)blocked=true;
            for(auto entry:a.continuations)if(entry>=first&&entry<finish)blocked=true;
            for(const auto&[entry,h]:a.cfg.hooks)if(entry>=first&&entry<finish)blocked=true;
            for(const auto&[name,entry]:a.cfg.data)if(entry>=first&&entry<finish)blocked=true;
            for(auto p=incoming.lower_bound(first);p!=incoming.end()&&p->first<finish;++p)if(p->second<first||p->second>=finish)blocked=true;
            const auto offset=a.img.Offset(first);const auto*section=a.img.SectionAt(first);
            if(blocked||offset<0||!section||finish>uint64_t(section->va)+section->rsize||uint64_t(offset)+finish-first>a.img.file.size())continue;
            uint32_t cursor=first;
            for(auto pc:body)if(pc>=first&&pc<finish){const auto*in=a.InsnAt(pc);if(!in||pc!=cursor){blocked=true;break;}cursor+=in->len;}
            if(blocked||cursor!=finish)continue;
            auto proof=AnalyzeGatherPrimitiveEffects(std::span(a.img.file.data()+offset,size_t(finish-first)),first,primitive,writers,leaves);
            if(proof){result.push_back({owner,std::move(*proof)});break;}
        }
    }return result;
}
// Move whole definitions only: guest flags,prologues,empty paths and weak
// override semantics stay in the original emitted function. Named host bindings,
// tracing and owner hooks stay in ordinary partitions to avoid same-TU collisions.
inline std::set<uint32_t> GatherPrimitiveColocatedOwners(const Analysis&a,std::span<const GatherPrimitiveRegion>regions){
    std::set<uint32_t>result;
    for(const auto&r:regions){
        if(!r.effects.frame_inputs_invariant||!a.functions.count(r.entry)||a.cfg.trace.count(r.entry))continue;
        bool bound=false;for(const auto&[name,entry]:a.cfg.symbols)if(entry==r.entry){bound=true;break;}
        if(bound)continue;const auto body=a.Body(r.entry);if(body.empty()||body.front()!=r.entry)continue;
        if(std::any_of(body.begin(),body.end(),[&](uint32_t pc){return a.cfg.hooks.count(pc)!=0;}))continue;
        result.insert(r.entry);
    }return result;
}
} // namespace temp_recomp
