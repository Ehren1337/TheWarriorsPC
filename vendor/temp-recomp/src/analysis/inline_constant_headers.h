// Local shader-constant header candidates, not complete producer/ABI proofs.
// No title addresses or function boundaries. A match never installs a binding.
#pragma once
#include <Zydis/Zydis.h>
#include <cstdint>
#include <optional>
#include <span>
namespace temp_recomp {
struct InlineConstantHeader {
    uint32_t bytes=0,store_offset=0,words=0,word_shift=0;
};
inline std::optional<InlineConstantHeader> RecognizeInlineConstantHeader(
    const ZydisDecoder&decoder,std::span<const uint8_t>code){
    auto decode=[&](size_t at,ZydisDecodedInstruction&in,ZydisDecodedOperand*op){
        return at<code.size()&&ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder,code.data()+at,code.size()-at,&in,op));
    };
    auto destination=[](const ZydisDecodedOperand&o){
        return o.type==ZYDIS_OPERAND_TYPE_MEMORY&&o.size==32&&
            (o.mem.segment==ZYDIS_REGISTER_DS||o.mem.segment==ZYDIS_REGISTER_SS);
    };
    ZydisDecodedInstruction first;ZydisDecodedOperand a[ZYDIS_MAX_OPERAND_COUNT];
    if(!decode(0,first,a)||first.operand_count_visible!=2)return {};
    if(first.mnemonic==ZYDIS_MNEMONIC_MOV&&destination(a[0])&&a[1].type==ZYDIS_OPERAND_TYPE_IMMEDIATE){
        const uint32_t value=uint32_t(a[1].imm.value.u),words=value>>18;
        if(words>=4&&words<=768&&!(words&3)&&value==((words<<18)|0xb80u))
            return InlineConstantHeader{first.length,0,words,0};
        return {};
    }
    if(first.mnemonic!=ZYDIS_MNEMONIC_SHL||a[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||a[0].size!=32||
        a[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||a[1].imm.value.u<18||a[1].imm.value.u>21)return {};
    const auto reg=a[0].reg.value;const uint32_t shift=uint32_t(a[1].imm.value.u);
    // Scheduling may interleave ordinary work with the header expression.
    // Observe only a bounded local def/use chain; never skip a write to any
    // alias of its register. All instructions still execute in generated code.
    uint32_t offset=first.length,skipped=0;bool combined=false;
    for(unsigned step=0;step<6 && offset<32;++step){
        ZydisDecodedInstruction in;ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        if(!decode(offset,in,op)||offset+in.length>32)return {};
        // The shift clears all bits in the method field. ADD and OR then
        // produce the same header, while the original instructions set flags.
        if(!combined && (in.mnemonic==ZYDIS_MNEMONIC_ADD || in.mnemonic==ZYDIS_MNEMONIC_OR) &&
           in.operand_count_visible==2 &&
           op[0].type==ZYDIS_OPERAND_TYPE_REGISTER && op[0].size==32 && op[0].reg.value==reg &&
           op[1].type==ZYDIS_OPERAND_TYPE_IMMEDIATE && op[1].imm.value.u==0xb80){
            combined=true;offset+=in.length;continue;
        }
        if(combined && in.mnemonic==ZYDIS_MNEMONIC_MOV && in.operand_count_visible==2 &&
           destination(op[0]) && op[1].type==ZYDIS_OPERAND_TYPE_REGISTER && op[1].size==32 && op[1].reg.value==reg)
            return InlineConstantHeader{offset+in.length,offset,0,shift-18};
        // These observed scheduler operations have no hidden control transfer.
        // Keep the allowlist narrow: calls, branches, strings, prefixes and other
        // arithmetic are not evidence for the same expression.
        if(skipped++>=4 || in.operand_count_visible!=2 ||
           (in.mnemonic!=ZYDIS_MNEMONIC_MOV && in.mnemonic!=ZYDIS_MNEMONIC_SUB && in.mnemonic!=ZYDIS_MNEMONIC_SHL) ||
           in.attributes&(ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE))return {};
        for(unsigned k=0;k<in.operand_count;++k){
            if(op[k].type==ZYDIS_OPERAND_TYPE_REGISTER && (op[k].actions&ZYDIS_OPERAND_ACTION_MASK_WRITE) &&
               ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32,op[k].reg.value)==reg)return {};
            if(op[k].type==ZYDIS_OPERAND_TYPE_MEMORY &&
               op[k].mem.segment!=ZYDIS_REGISTER_DS && op[k].mem.segment!=ZYDIS_REGISTER_SS)return {};
        }
        offset+=in.length;
    }
    return {};
}
} // namespace temp_recomp
