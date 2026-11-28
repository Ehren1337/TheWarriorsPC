// Automatic admission from complete original bodies plus analyzed boundaries.
#pragma once
#include "analysis.h"
#include "surface_lock_layout.h"
namespace temp_recomp {
inline std::optional<SurfaceLockLayoutBinding> FindNativeSurfaceLockBinding(const Analysis&a) {
    const auto lock=a.cfg.symbols.find("Lock2DSurface"),block=a.cfg.symbols.find("D3D_BlockOnResource");
    if(lock==a.cfg.symbols.end()||block==a.cfg.symbols.end()||!lock->second||!block->second)return {};
    if(a.cfg.abi.count("Lock2DSurface"))return {}; // This complete shape is the ordinary six-stack ABI.
    auto bytes=[&](uint32_t va,uint32_t n)->std::span<const uint8_t>{
        auto offset=a.img.Offset(va);auto*s=a.img.SectionAt(va);
        if(offset<0||!s||uint64_t(offset)+n>a.img.file.size()||uint64_t(va)+n>uint64_t(s->va)+s->rsize)return {};
        return {a.img.file.data()+offset,n};
    };
    auto code=bytes(lock->second,155);if(code.size()!=155)return {};
    const uint32_t layout=lock->second+63+surface_lock_detail::Word(code,59);
    const uint32_t table=surface_lock_detail::Word(code,93);
    auto candidate=RecognizeSurfaceLockLayout(code,lock->second,bytes(layout,547),layout,block->second,table);
    if(!candidate)return {};
    auto table_section=a.img.SectionAt(table);
    // Original libraries may combine code and mutable data in one section.
    // Runtime uses a fresh borrowed table lookup after readback; no cached value.
    if(!table_section||bytes(table,256).size()!=256)return {};
    for(auto [begin,n]:{std::pair{lock->second,155u},std::pair{layout,547u}}) {
        if(!a.functions.count(begin)||a.cfg.trace.count(begin))return {};
        auto section=a.img.SectionAt(begin);if(!section||!(section->flags&xbe::kExecutable))return {};
        uint32_t next=begin;
        for(uint32_t at:a.Body(begin)){auto*in=a.InsnAt(at);if(at!=next||!in||!in->len)return {};next+=in->len;}
        if(next!=begin+n)return {};
        auto interior=[&](uint32_t at){return at>begin&&uint64_t(at)<uint64_t(begin)+n;};
        for(uint32_t at:a.functions)if(interior(at))return {};
        for(uint32_t at:a.continuations)if(interior(at))return {};
        for(const auto&[at,in]:a.insns_)if(interior(in.target)&&!(at>=begin&&at<begin+n)&&
            (in.flow==Flow::Call||in.flow==Flow::Jmp||in.flow==Flow::Jcc))return {};
        for(const auto&[at,jt]:a.jump_tables)for(uint32_t target:jt.targets)if(interior(target))return {};
        for(const auto&[at,h]:a.cfg.hooks){
            if(at>=begin&&at<begin+n)return {};
            for(auto*e:{&h.on_true,&h.on_false})if(e->set&&!e->ret&&interior(e->to))return {};
        }
        for(const auto&[name,at]:a.cfg.symbols)
            if(at>=begin&&at<begin+n&&!(at==lock->second&&name=="Lock2DSurface"))return {};
        for(const auto&[name,at]:a.cfg.data)if(at>=begin&&at<begin+n)return {};
    }
    return candidate;
}
} // namespace temp_recomp
