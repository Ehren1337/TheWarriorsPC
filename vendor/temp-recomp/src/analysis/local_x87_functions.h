#pragma once
#include "analysis.h"
#include <optional>

namespace temp_recomp {
// Admission is based on decoded operations and control flow,never title names
// or addresses. Small functions keep the original path to avoid copy overhead.
inline bool LocalX87Operation(ZydisMnemonic m){
    switch(m){
    case ZYDIS_MNEMONIC_FLD:case ZYDIS_MNEMONIC_FILD:case ZYDIS_MNEMONIC_FST:case ZYDIS_MNEMONIC_FSTP:
    case ZYDIS_MNEMONIC_FIST:case ZYDIS_MNEMONIC_FISTP:
    case ZYDIS_MNEMONIC_FADD:case ZYDIS_MNEMONIC_FADDP:case ZYDIS_MNEMONIC_FIADD:
    case ZYDIS_MNEMONIC_FSUB:case ZYDIS_MNEMONIC_FSUBP:case ZYDIS_MNEMONIC_FISUB:
    case ZYDIS_MNEMONIC_FSUBR:case ZYDIS_MNEMONIC_FSUBRP:case ZYDIS_MNEMONIC_FISUBR:
    case ZYDIS_MNEMONIC_FMUL:case ZYDIS_MNEMONIC_FMULP:case ZYDIS_MNEMONIC_FIMUL:
    case ZYDIS_MNEMONIC_FDIV:case ZYDIS_MNEMONIC_FDIVP:case ZYDIS_MNEMONIC_FIDIV:
    case ZYDIS_MNEMONIC_FDIVR:case ZYDIS_MNEMONIC_FDIVRP:case ZYDIS_MNEMONIC_FIDIVR:
    case ZYDIS_MNEMONIC_FXCH:case ZYDIS_MNEMONIC_FCOM:case ZYDIS_MNEMONIC_FCOMP:
    case ZYDIS_MNEMONIC_FUCOM:case ZYDIS_MNEMONIC_FUCOMP:case ZYDIS_MNEMONIC_FICOM:case ZYDIS_MNEMONIC_FICOMP:
    case ZYDIS_MNEMONIC_FCOMPP:case ZYDIS_MNEMONIC_FUCOMPP:case ZYDIS_MNEMONIC_FCOMI:case ZYDIS_MNEMONIC_FCOMIP:
    case ZYDIS_MNEMONIC_FUCOMI:case ZYDIS_MNEMONIC_FUCOMIP:case ZYDIS_MNEMONIC_FTST:
    case ZYDIS_MNEMONIC_FCHS:case ZYDIS_MNEMONIC_FABS:case ZYDIS_MNEMONIC_FSQRT:case ZYDIS_MNEMONIC_FRNDINT:
    case ZYDIS_MNEMONIC_FLD1:case ZYDIS_MNEMONIC_FLDZ:case ZYDIS_MNEMONIC_FLDPI:case ZYDIS_MNEMONIC_FLDL2E:
    case ZYDIS_MNEMONIC_FLDL2T:case ZYDIS_MNEMONIC_FLDLN2:case ZYDIS_MNEMONIC_FLDLG2:
    case ZYDIS_MNEMONIC_FLDCW:case ZYDIS_MNEMONIC_FNSTCW:case ZYDIS_MNEMONIC_FNSTSW:case ZYDIS_MNEMONIC_FNCLEX:
    case ZYDIS_MNEMONIC_FCMOVB:case ZYDIS_MNEMONIC_FCMOVBE:case ZYDIS_MNEMONIC_FCMOVE:case ZYDIS_MNEMONIC_FCMOVNB:
    case ZYDIS_MNEMONIC_FCMOVNBE:case ZYDIS_MNEMONIC_FCMOVNE:case ZYDIS_MNEMONIC_FCMOVNU:case ZYDIS_MNEMONIC_FCMOVU:
        return true;
    default:return false;
    }
}
inline std::optional<unsigned> LocalX87Function(const Analysis&an,uint32_t entry,const std::vector<uint32_t>&body){
    if(body.size()<64||an.cfg.trace.contains(entry)||an.seh_prologue_owners.contains(entry))return {};
    const std::set<uint32_t> members(body.begin(),body.end());unsigned floating=0,calls=0;
    for(auto va:body){
        const auto*flow=an.InsnAt(va);ZydisDecodedInstruction in;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if(!flow||!an.Decode(va,in,ops)||an.cfg.hooks.count(va)||an.continuations.contains(va)||an.nonlocal_calls.contains(va))return {};
        switch(flow->flow){
        case Flow::Normal:case Flow::Ret:break;
        case Flow::Call:if(!flow->target||++calls>4)return {};break;
        case Flow::Jcc:case Flow::Jmp:if(!members.contains(flow->target))return {};break;
        default:return {};
        }
        if(flow->flow==Flow::Normal||flow->flow==Flow::Call||flow->flow==Flow::Jcc)
            if(!members.contains(va+flow->len))return {};
        for(unsigned i=0;i<in.operand_count;++i)
            if(ops[i].type==ZYDIS_OPERAND_TYPE_MEMORY&&ops[i].mem.segment==ZYDIS_REGISTER_FS)return {};
        const auto m=in.mnemonic;
        const char*name=ZydisMnemonicGetString(m);
        if(!name)return {};
        if(in.attributes&ZYDIS_ATTRIB_IS_PRIVILEGED)return {};
        if(name[0]=='f'){
            if(!LocalX87Operation(m))return {};
            ++floating;
        }else{
            // Keep opaque system/SIMD/context operations outside this pass.
            switch(in.meta.category){
            case ZYDIS_CATEGORY_BINARY:case ZYDIS_CATEGORY_BITBYTE:case ZYDIS_CATEGORY_CALL:
            case ZYDIS_CATEGORY_CMOV:case ZYDIS_CATEGORY_COND_BR:case ZYDIS_CATEGORY_DATAXFER:
            case ZYDIS_CATEGORY_FLAGOP:case ZYDIS_CATEGORY_LOGICAL:case ZYDIS_CATEGORY_NOP:
            case ZYDIS_CATEGORY_POP:case ZYDIS_CATEGORY_PUSH:case ZYDIS_CATEGORY_RET:
            case ZYDIS_CATEGORY_ROTATE:case ZYDIS_CATEGORY_SETCC:case ZYDIS_CATEGORY_SHIFT:
            case ZYDIS_CATEGORY_UNCOND_BR:case ZYDIS_CATEGORY_WIDENOP:break;
            default:
                if(m!=ZYDIS_MNEMONIC_LEA&&m!=ZYDIS_MNEMONIC_LEAVE&&m!=ZYDIS_MNEMONIC_CDQ&&
                   m!=ZYDIS_MNEMONIC_CWD&&m!=ZYDIS_MNEMONIC_CBW&&m!=ZYDIS_MNEMONIC_CWDE)return {};
            }
            for(unsigned i=0;i<in.operand_count_visible;++i)if(ops[i].type==ZYDIS_OPERAND_TYPE_REGISTER){
                const auto c=ZydisRegisterGetClass(ops[i].reg.value);
                if(c!=ZYDIS_REGCLASS_GPR8&&c!=ZYDIS_REGCLASS_GPR16&&c!=ZYDIS_REGCLASS_GPR32)return {};
            }
        }
        switch(m){
        case ZYDIS_MNEMONIC_EMMS:case ZYDIS_MNEMONIC_INT:case ZYDIS_MNEMONIC_INT3:case ZYDIS_MNEMONIC_INTO:
        case ZYDIS_MNEMONIC_CPUID:case ZYDIS_MNEMONIC_RDTSC:case ZYDIS_MNEMONIC_RDTSCP:
        case ZYDIS_MNEMONIC_SYSCALL:case ZYDIS_MNEMONIC_SYSENTER:case ZYDIS_MNEMONIC_IRET:
            return {};
        default:break;
        }
    }
    return floating>=64?std::optional<unsigned>(floating):std::nullopt;
}
}
