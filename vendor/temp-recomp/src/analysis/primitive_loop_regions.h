#pragma once
#include "primitive_loop_effects.h"
#include "vertex_attribute_groups.h"
namespace temp_recomp {
inline std::vector<PrimitiveLoopEffects>FindPrimitiveLoopEffects(const Analysis&a){
    auto begin=a.cfg.symbols.find("D3DDevice_Begin"),end=a.cfg.symbols.find("D3DDevice_End");
    if(begin==a.cfg.symbols.end()||end==a.cfg.symbols.end()||!begin->second||!end->second)return {};
    for(const auto&[name,at]:a.cfg.symbols)if((at==begin->second&&name!="D3DDevice_Begin")||(at==end->second&&name!="D3DDevice_End"))return {};
    VertexAttributeGroups groups(a);std::vector<PrimitiveWriterTarget>writers;
    for(auto[target,kind]:groups.Writers())writers.push_back({target,kind});if(writers.empty())return {};
    std::multimap<uint32_t,uint32_t>incoming;
    for(const auto&[at,in]:a.insns_)if(in.flow==Flow::Call||in.flow==Flow::Jmp||in.flow==Flow::Jcc)incoming.emplace(in.target,at);
    for(const auto&[at,table]:a.jump_tables)for(auto target:table.targets)incoming.emplace(target,at);
    std::vector<PrimitiveLoopEffects>result;
    for(auto owner:a.functions){if(a.cfg.trace.count(owner))continue;auto body=a.Body(owner);if(body.empty())continue;
        const auto*last=a.InsnAt(body.back());if(!last||last->flow!=Flow::Jmp||last->target!=end->second)continue;
        if(std::none_of(body.begin(),body.end(),[&](auto at){auto in=a.InsnAt(at);return in&&in->flow==Flow::Call&&in->target==begin->second;}))continue;
        const uint64_t finish=uint64_t(body.back())+last->len;if(finish<=owner||finish-owner>4096)continue;
        bool blocked=false;
        for(auto entry:a.functions)if(entry>owner&&entry<finish)blocked=true;
        for(auto entry:a.continuations)if(entry>=owner&&entry<finish)blocked=true;
        for(const auto&[at,h]:a.cfg.hooks){if(at>=owner&&at<finish)blocked=true;for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret&&exit->to>owner&&exit->to<finish)blocked=true;}
        for(auto p=incoming.upper_bound(owner);p!=incoming.end()&&p->first<finish;++p)if(p->second<owner||p->second>=finish)blocked=true;
        for(const auto&[name,at]:a.cfg.data)if(at>=owner&&at<finish)blocked=true;
        if(blocked)continue;
        const auto offset=a.img.Offset(owner);const auto*section=a.img.SectionAt(owner);
        if(offset<0||!section||finish>uint64_t(section->va)+section->rsize||uint64_t(offset)+finish-owner>a.img.file.size())continue;
        uint32_t cursor=owner;bool covered=true;for(auto at:body){auto in=a.InsnAt(at);if(at!=cursor||!in){covered=false;break;}cursor+=in->len;}
        if(!covered||cursor!=finish)continue;
        auto proof=AnalyzePrimitiveLoopEffects(std::span(a.img.file.data()+offset,size_t(finish-owner)),owner,begin->second,end->second,writers);
        if(proof)result.push_back(std::move(*proof));
    }
    // A non-empty counted body may use roots already prepared in registers.
    // Setup remains original and outside the lease; no opaque call is admitted.
    for(auto owner:a.functions){
        if(a.cfg.trace.count(owner)||std::any_of(result.begin(),result.end(),[&](const auto&r){return r.entry==owner;}))continue;
        auto body=a.Body(owner);size_t begin_index=SIZE_MAX;unsigned begins=0;
        for(size_t i=0;i<body.size();++i){auto in=a.InsnAt(body[i]);if(in&&in->flow==Flow::Call&&in->target==begin->second){begin_index=i;++begins;}}
        if(begins!=1||begin_index==0)continue;
        ZydisDecodedInstruction push{};ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
        if(!a.Decode(body[begin_index-1],push,ops)||push.mnemonic!=ZYDIS_MNEMONIC_PUSH||push.operand_width!=32||push.operand_count_visible!=1||
           ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||body[begin_index-1]+push.length!=body[begin_index]||ops[0].imm.value.u<1||ops[0].imm.value.u>10)continue;
        const uint32_t primitive=uint32_t(ops[0].imm.value.u);
        for(size_t i=begin_index+1;i<body.size();++i){if(std::any_of(result.begin(),result.end(),[&](const auto&r){return r.entry==owner;}))break;auto terminal=a.InsnAt(body[i]);
            if(!terminal||(terminal->flow!=Flow::Call&&terminal->flow!=Flow::Jmp)||terminal->target!=end->second)continue;
            for(size_t j=begin_index+1;j<i;++j){auto back=a.InsnAt(body[j]);if(!back||back->flow!=Flow::Jcc||back->target>=body[j]||back->target<=body[begin_index])continue;
                const uint32_t first=back->target,last=body[i];const uint64_t finish=uint64_t(last)+terminal->len;
                if(finish<=first||finish-first>4096)continue;bool blocked=false;
                for(auto entry:a.functions)if(entry>=first&&entry<last)blocked=true;
                for(auto entry:a.continuations)if(entry>=first&&entry<last)blocked=true;
                for(const auto&[at,h]:a.cfg.hooks){if(at>=first&&at<last)blocked=true;for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret&&exit->to>=first&&exit->to<last)blocked=true;}
                for(auto p=incoming.lower_bound(first);p!=incoming.end()&&p->first<last;++p)if(p->second<first||p->second>=last)blocked=true;
                for(const auto&[name,at]:a.cfg.data)if(at>=first&&at<last)blocked=true;
                if(blocked)continue;const auto offset=a.img.Offset(first);const auto*section=a.img.SectionAt(first);
                if(offset<0||!section||finish>uint64_t(section->va)+section->rsize||uint64_t(offset)+finish-first>a.img.file.size())continue;
                uint32_t cursor=first;for(auto at:body)if(at>=first&&at<finish){auto in=a.InsnAt(at);if(!in||at!=cursor){blocked=true;break;}cursor+=in->len;}
                if(blocked||cursor!=finish)continue;
                auto proof=AnalyzeRegisterPrimitiveLoopEffects(std::span(a.img.file.data()+offset,size_t(finish-first)),first,end->second,primitive,writers);
                if(proof){proof->entry=owner;result.push_back(std::move(*proof));break;}
            }
        }
    }
    // A frame-local countdown can own a group of vertices per iteration.
    // Setup and the saved-register tail remain original. Discover all roots
    // from the checked instruction sequence,not title-specific addresses.
    for(auto owner:a.functions){
        if(a.cfg.trace.count(owner)||std::any_of(result.begin(),result.end(),[&](const auto&r){return r.entry==owner;}))continue;
        auto body=a.Body(owner);size_t bi=SIZE_MAX;unsigned begins=0;
        for(size_t i=0;i<body.size();++i){auto in=a.InsnAt(body[i]);if(in&&in->flow==Flow::Call&&in->target==begin->second){bi=i;++begins;}}
        if(begins!=1||bi==0)continue;
        ZydisDecodedInstruction push{};ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
        if(!a.Decode(body[bi-1],push,ops)||push.mnemonic!=ZYDIS_MNEMONIC_PUSH||push.operand_width!=32||push.operand_count_visible!=1||
           ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||body[bi-1]+push.length!=body[bi]||ops[0].imm.value.u<1||ops[0].imm.value.u>10)continue;
        for(size_t i=bi+1;i<body.size();++i){auto terminal=a.InsnAt(body[i]);
            if(!terminal||(terminal->flow!=Flow::Call&&terminal->flow!=Flow::Jmp)||terminal->target!=end->second)continue;
            for(size_t j=bi+1;j<i;++j){auto back=a.InsnAt(body[j]);if(!back||back->flow!=Flow::Jcc||back->target>=body[j]||back->target<=body[bi])continue;
                std::array<uint32_t,2>starts{back->target,0};
                auto loop=std::lower_bound(body.begin(),body.end(),back->target);
                if(loop!=body.begin()&&loop!=body.end()&&*loop==back->target){
                    const auto prefix_at=*std::prev(loop);const auto prefix=a.InsnAt(prefix_at);
                    if(prefix&&prefix->flow==Flow::Jmp&&prefix->target==back->target&&back->target-prefix_at<=32)starts[1]=prefix_at;
                }
                for(const uint32_t first:starts){if(!first)continue;
                    const uint64_t finish=uint64_t(body[i])+terminal->len;
                    if(finish<=first||finish-first>4096)continue;
                    const auto offset=a.img.Offset(first);const auto*section=a.img.SectionAt(first);
                    if(offset<0||!section||finish>uint64_t(section->va)+section->rsize||uint64_t(offset)+finish-first>a.img.file.size())continue;
                    bool blocked=false;uint32_t cursor=first;
                    for(auto at:body)if(at>=first&&at<finish){auto in=a.InsnAt(at);
                        if(!in||at<cursor){blocked=true;break;}
                        if(at!=cursor){
                            if(first==back->target||at!=back->target){blocked=true;break;}
                            while(cursor<at){primitive_loop_detail::Instruction pad{};pad.at=cursor;
                                if(!a.Decode(cursor,pad.in,pad.op.data())||!pad.in.length||cursor+pad.in.length>at||!primitive_loop_detail::AlignmentNop(pad)){blocked=true;break;}
                                cursor+=pad.in.length;
                            }
                            if(blocked)break;
                        }
                        cursor+=in->len;
                    }
                    if(blocked||cursor!=finish)continue;
                    const auto bytes=std::span(a.img.file.data()+offset,size_t(finish-first));
                    auto proof=AnalyzeStackCountedPrimitiveEffects(bytes,first,end->second,uint32_t(ops[0].imm.value.u),writers);
                    if(!proof)proof=AnalyzeMultiSourcePrimitiveEffects(bytes,first,end->second,uint32_t(ops[0].imm.value.u),writers);
                    if(!proof)continue;const uint32_t last=proof->end;const bool multiple=!proof->sources.empty();
                    auto owned=[&](uint32_t at){return at>=first&&(multiple?at<last:at<=last);};
                    for(auto entry:a.functions)if(owned(entry)){
                        const bool gap_guess=multiple&&entry>first&&entry<back->target&&a.speculative_gap_entries.count(entry)&&
                            !a.cfg.functions.count(entry)&&!a.cfg.function_ends.count(entry)&&!a.cfg.trace.count(entry)&&
                            std::none_of(a.cfg.symbols.begin(),a.cfg.symbols.end(),[&](const auto&s){return s.second==entry;});
                        if(!gap_guess)blocked=true;
                    }
                    for(auto entry:a.continuations)if(owned(entry))blocked=true;
                    for(const auto&[at,h]:a.cfg.hooks){if(owned(at))blocked=true;for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret&&owned(exit->to))blocked=true;}
                    for(auto p=incoming.lower_bound(first);p!=incoming.end()&&p->first<=last;++p)if(owned(p->first)&&(p->second<first||p->second>=last))blocked=true;
                    for(const auto&[name,at]:a.cfg.data)if(owned(at))blocked=true;
                    if(!blocked){proof->entry=owner;result.push_back(std::move(*proof));break;}
                }
                if(std::any_of(result.begin(),result.end(),[&](const auto&r){return r.entry==owner;}))break;
            }
            if(std::any_of(result.begin(),result.end(),[&](const auto&r){return r.entry==owner;}))break;
        }
    }
    // Increasing saved index with a fixed frame limit and optional sources.
    // Original setup/zero-count branches and End stay outside ownership.
    for(auto owner:a.functions){
        if(a.cfg.trace.count(owner)||std::any_of(result.begin(),result.end(),[&](const auto&r){return r.entry==owner;}))continue;
        const auto body=a.Body(owner);size_t bi=SIZE_MAX;unsigned begins=0;
        for(size_t j=0;j<body.size();++j){const auto in=a.InsnAt(body[j]);if(in&&in->flow==Flow::Call&&in->target==begin->second){bi=j;++begins;}}
        if(begins!=1||bi==0)continue;ZydisDecodedInstruction push{};ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
        if(!a.Decode(body[bi-1],push,ops)||push.mnemonic!=ZYDIS_MNEMONIC_PUSH||push.operand_width!=32||push.operand_count_visible!=1||
           ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||body[bi-1]+push.length!=body[bi]||ops[0].imm.value.u<1||ops[0].imm.value.u>10)continue;
        for(size_t i=bi+1;i<body.size();++i){const auto terminal=a.InsnAt(body[i]);if(!terminal||(terminal->flow!=Flow::Call&&terminal->flow!=Flow::Jmp)||terminal->target!=end->second||i<=bi+1)continue;
            const auto back=a.InsnAt(body[i-1]);if(!back||back->flow!=Flow::Jcc||back->target<=body[bi]||back->target>=body[i-1])continue;
            const uint32_t first=back->target,last=body[i];const uint64_t finish=uint64_t(last)+terminal->len;
            if(finish<=first||finish-first>4096)continue;const auto offset=a.img.Offset(first);const auto*section=a.img.SectionAt(first);
            if(offset<0||!section||finish>uint64_t(section->va)+section->rsize||uint64_t(offset)+finish-first>a.img.file.size())continue;
            bool blocked=false;uint32_t cursor=first;
            for(auto at:body)if(at>=first&&at<finish){const auto in=a.InsnAt(at);if(!in||at!=cursor){blocked=true;break;}cursor+=in->len;}
            if(blocked||cursor!=finish)continue;
            auto proof=AnalyzeIndexedPrimitiveEffects(std::span(a.img.file.data()+offset,size_t(finish-first)),first,end->second,uint32_t(ops[0].imm.value.u),writers);if(!proof||proof->end!=last)continue;
            for(auto entry:a.functions)if(entry>=first&&entry<last)blocked=true;
            for(auto entry:a.continuations)if(entry>=first&&entry<last)blocked=true;
            for(const auto&[at,h]:a.cfg.hooks){if(at>=first&&at<last)blocked=true;for(const auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret&&exit->to>=first&&exit->to<last)blocked=true;}
            for(auto ref=incoming.lower_bound(first);ref!=incoming.end()&&ref->first<last;++ref)if(ref->second<first||ref->second>=last)blocked=true;
            for(const auto&[name,at]:a.cfg.data)if(at>=first&&at<last)blocked=true;
            if(!blocked){proof->entry=owner;result.push_back(std::move(*proof));break;}
        }
    }
    // Guarded countdown with witnessed saved/frame roots. Prefix, zero-count
    // path and End stay original. The proof derives the actual owned start.
    for(auto owner:a.functions){
        if(a.cfg.trace.count(owner)||std::any_of(result.begin(),result.end(),[&](const auto&r){return r.entry==owner;}))continue;
        const auto body=a.Body(owner);size_t bi=SIZE_MAX;unsigned begins=0;
        for(size_t j=0;j<body.size();++j){const auto in=a.InsnAt(body[j]);if(in&&in->flow==Flow::Call&&in->target==begin->second){bi=j;++begins;}}
        if(begins!=1||bi==0||bi+1>=body.size())continue;ZydisDecodedInstruction push{};ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
        if(!a.Decode(body[bi-1],push,ops)||push.mnemonic!=ZYDIS_MNEMONIC_PUSH||push.operand_width!=32||push.operand_count_visible!=1||
            ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||body[bi-1]+push.length!=body[bi]||ops[0].imm.value.u<1||ops[0].imm.value.u>10)continue;
        const auto begin_call=a.InsnAt(body[bi]);if(!begin_call)continue;const uint32_t prefix=body[bi]+begin_call->len;
        for(size_t i=bi+1;i<body.size();++i){const auto terminal=a.InsnAt(body[i]);if(!terminal||(terminal->flow!=Flow::Call&&terminal->flow!=Flow::Jmp)||terminal->target!=end->second||i<=bi+1)continue;
            const auto back=a.InsnAt(body[i-1]);if(!back||back->flow!=Flow::Jcc||back->target<=prefix||back->target>=body[i-1])continue;
            const uint64_t finish=uint64_t(body[i])+terminal->len;if(finish<=prefix||finish-prefix>4096)continue;
            const auto offset=a.img.Offset(prefix);const auto*section=a.img.SectionAt(prefix);
            if(offset<0||!section||finish>uint64_t(section->va)+section->rsize||uint64_t(offset)+finish-prefix>a.img.file.size())continue;
            bool blocked=false;uint32_t cursor=prefix;
            for(auto at:body)if(at>=prefix&&at<finish){const auto in=a.InsnAt(at);if(!in||at<cursor){blocked=true;break;}
                while(cursor<at){primitive_loop_detail::Instruction pad{};pad.at=cursor;
                    if(at>back->target||!a.Decode(cursor,pad.in,pad.op.data())||!pad.in.length||cursor+pad.in.length>at||!primitive_loop_detail::AlignmentNop(pad)){blocked=true;break;}cursor+=pad.in.length;
                }
                if(blocked)break;cursor+=in->len;
            }
            if(blocked||cursor!=finish)continue;
            auto proof=AnalyzeWitnessedPrimitiveEffects(std::span(a.img.file.data()+offset,size_t(finish-prefix)),prefix,end->second,uint32_t(ops[0].imm.value.u),writers);
            if(!proof||proof->end!=body[i])continue;const uint32_t first=proof->begin,last=proof->end;
            for(auto entry:a.functions)if(entry>=first&&entry<last)blocked=true;
            for(auto entry:a.continuations)if(entry>=first&&entry<last)blocked=true;
            for(const auto&[at,h]:a.cfg.hooks){if(at>=first&&at<last)blocked=true;for(const auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret&&exit->to>=first&&exit->to<last)blocked=true;}
            for(auto ref=incoming.lower_bound(first);ref!=incoming.end()&&ref->first<last;++ref)if(ref->second<first||ref->second>=last)blocked=true;
            for(const auto&[name,at]:a.cfg.data)if(at>=first&&at<last)blocked=true;
            if(!blocked){proof->entry=owner;result.push_back(std::move(*proof));break;}
        }
    }

    // Forward-only fixed sequences use the same signature-discovered writers.
    for(auto owner:a.functions){
        if(a.cfg.trace.count(owner)||std::any_of(result.begin(),result.end(),[&](const auto&r){return r.entry==owner;}))continue;
        auto body=a.Body(owner);size_t bi=SIZE_MAX;unsigned begins=0;
        for(size_t i=0;i<body.size();++i){auto in=a.InsnAt(body[i]);if(in&&in->flow==Flow::Call&&in->target==begin->second){bi=i;++begins;}}
        if(begins!=1||bi==0||bi+1>=body.size())continue;
        ZydisDecodedInstruction push{};ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
        if(!a.Decode(body[bi-1],push,ops)||push.mnemonic!=ZYDIS_MNEMONIC_PUSH||push.operand_width!=32||push.operand_count_visible!=1||
           ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||body[bi-1]+push.length!=body[bi]||ops[0].imm.value.u<1||ops[0].imm.value.u>10)continue;
        const auto begin_call=a.InsnAt(body[bi]);const uint32_t first=body[bi+1];if(!begin_call||body[bi]+begin_call->len!=first)continue;
        for(size_t i=bi+1;i<body.size();++i){auto terminal=a.InsnAt(body[i]);if(!terminal||(terminal->flow!=Flow::Call&&terminal->flow!=Flow::Jmp)||terminal->target!=end->second)continue;
            const uint64_t finish=uint64_t(body[i])+terminal->len;if(finish<=first||finish-first>4096)continue;
            const auto offset=a.img.Offset(first);const auto*section=a.img.SectionAt(first);
            if(offset<0||!section||finish>uint64_t(section->va)+section->rsize||uint64_t(offset)+finish-first>a.img.file.size())continue;
            bool blocked=false;uint32_t cursor=first;
            for(size_t j=bi+1;j<=i;++j){auto in=a.InsnAt(body[j]);if(!in||body[j]!=cursor){blocked=true;break;}cursor+=in->len;}
            if(blocked||cursor!=finish)continue;
            auto proof=AnalyzeFixedPrimitiveEffects(std::span(a.img.file.data()+offset,size_t(finish-first)),first,end->second,uint32_t(ops[0].imm.value.u),writers);if(!proof)continue;
            const uint32_t last=proof->end;
            for(auto entry:a.functions)if(entry>=first&&entry<last)blocked=true;
            for(auto entry:a.continuations)if(entry>=first&&entry<last)blocked=true;
            for(const auto&[at,h]:a.cfg.hooks){if(at>=first&&at<last)blocked=true;for(auto*exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret&&exit->to>=first&&exit->to<last)blocked=true;}
            for(auto p=incoming.lower_bound(first);p!=incoming.end()&&p->first<last;++p)if(p->second<first||p->second>=last)blocked=true;
            for(const auto&[name,at]:a.cfg.data)if(at>=first&&at<last)blocked=true;
            if(!blocked){proof->entry=owner;result.push_back(std::move(*proof));break;}
        }
    }
    return result;
}
} // namespace temp_recomp
