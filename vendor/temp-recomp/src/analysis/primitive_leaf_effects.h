// Candidate helper effects discovered from immediate-primitive API callers.
// No title address list, native binding, footprint projection or replacement math.
#pragma once
#include "branched_leaf_effects.h"
#include "vertex_attribute_groups.h"
namespace temp_recomp {
struct PrimitiveLeafUse {uint32_t owner,call;};
struct PrimitiveLeafEffects {uint32_t entry;BranchedLeafEffects effects;std::vector<PrimitiveLeafUse>uses;};
inline std::vector<PrimitiveLeafEffects> FindPrimitiveLeafEffects(const Analysis&a){
    auto begin=a.cfg.symbols.find("D3DDevice_Begin"),end=a.cfg.symbols.find("D3DDevice_End");
    if(begin==a.cfg.symbols.end()||end==a.cfg.symbols.end()||!begin->second||!end->second||begin->second==end->second)return {};
    for(const auto&[name,at]:a.cfg.symbols)if((at==begin->second&&name!="D3DDevice_Begin")||(at==end->second&&name!="D3DDevice_End"))return {};
    VertexAttributeGroups groups(a);const auto writers=groups.Writers();
    std::map<uint32_t,std::vector<PrimitiveLeafUse>>uses;
    for(auto owner:a.functions){
        if(a.cfg.trace.count(owner))continue;
        const auto body=a.Body(owner);uint32_t first=0,last=0;unsigned begins=0,ends=0;
        for(auto at:body){auto in=a.InsnAt(at);if(!in)continue;
            if(in->flow==Flow::Call&&in->target==begin->second){first=at;++begins;}
            if((in->flow==Flow::Call||in->flow==Flow::Jmp)&&in->target==end->second){last=at;++ends;}
        }
        if(begins!=1||ends!=1||first>=last)continue;
        for(auto at:body)if(at>first&&at<last){auto in=a.InsnAt(at);
            if(in&&in->flow==Flow::Call&&in->target!=begin->second&&in->target!=end->second&&!writers.count(in->target))uses[in->target].push_back({owner,at});
        }
    }
    std::multimap<uint32_t,uint32_t>incoming;
    for(const auto&[at,in]:a.insns_)if(in.flow==Flow::Jcc||in.flow==Flow::Jmp||in.flow==Flow::Call)incoming.emplace(in.target,at);
    for(const auto&[at,table]:a.jump_tables)for(auto target:table.targets)incoming.emplace(target,at);
    for(const auto&[at,h]:a.cfg.hooks)for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret)incoming.emplace(exit->to,at);
    std::vector<PrimitiveLeafEffects>result;
    for(const auto&[entry,callers]:uses){
        if(!a.functions.count(entry)||a.cfg.trace.count(entry))continue;
        bool blocked=false;for(const auto&[name,at]:a.cfg.symbols)if(at==entry)blocked=true;
        const auto body=a.Body(entry);if(blocked||body.empty()||body.front()!=entry||body.size()>256)continue;
        const auto*last=a.InsnAt(body.back());if(!last||last->flow!=Flow::Ret)continue;
        const uint64_t finish=uint64_t(body.back())+last->len;if(finish<=entry||finish-entry>4096)continue;
        for(auto at:a.functions)if(at>entry&&at<finish)blocked=true;
        for(auto at:a.continuations)if(at>=entry&&at<finish)blocked=true;
        for(const auto&[at,h]:a.cfg.hooks)if(at>=entry&&at<finish)blocked=true;
        for(const auto&[name,at]:a.cfg.data)if(at>=entry&&at<finish)blocked=true;
        for(auto p=incoming.upper_bound(entry);p!=incoming.end()&&p->first<finish;++p)if(p->second<entry||p->second>=finish)blocked=true;
        if(blocked)continue;
        const auto offset=a.img.Offset(entry);const auto*section=a.img.SectionAt(entry);
        if(offset<0||!section||finish>uint64_t(section->va)+section->rsize||uint64_t(offset)+finish-entry>a.img.file.size())continue;
        auto proof=AnalyzeBranchedLeafEffects(std::span(a.img.file.data()+offset,size_t(finish-entry)));if(!proof)continue;
        for(const auto&path:proof->paths)for(auto pc:path.instruction_offsets){
            auto in=a.InsnAt(entry+pc);ZydisDecodedInstruction decoded;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if(!in||!std::binary_search(body.begin(),body.end(),entry+pc)||!a.Decode(entry+pc,decoded,ops)||in->len!=decoded.length)blocked=true;
        }
        if(!blocked)result.push_back({entry,std::move(*proof),callers});
    }
    return result;
}
} // namespace temp_recomp
