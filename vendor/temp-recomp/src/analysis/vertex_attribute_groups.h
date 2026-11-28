// Recompiler-side group discovery. No runtime/code generation changes here.
#pragma once
#include "analysis.h"
#include "vertex_attribute_writer.h"
#include <algorithm>
#include <span>

namespace temp_recomp {
struct VertexAttributeCall { uint32_t address,target; VertexAttributeWriterKind kind; };
struct VertexAttributeGroup {
    uint32_t entry=0,begin=0,end=0,instructions=0;
    std::vector<VertexAttributeCall> calls;
};

// A group is a bounded straight-line region of original calls. Its instructions
// must still execute in their original order. Discovery is not permission to
// defer updates, drop admission checks or hold a lock across an original fallback.
class VertexAttributeGroups {
public:
    explicit VertexAttributeGroups(const Analysis& an):an_(an) {
        barriers_.insert(an.functions.begin(),an.functions.end());
        barriers_.insert(an.continuations.begin(),an.continuations.end());
        for(const auto& [va,in]:an.insns_) {
            if(in.flow==Flow::Jcc||in.flow==Flow::Jmp)barriers_.insert(in.target);
        }
        for(const auto& [va,jt]:an.jump_tables)barriers_.insert(jt.targets.begin(),jt.targets.end());
        for(const auto& [va,h]:an.cfg.hooks) {
            hooks_.insert(va);barriers_.insert(va);
            for(auto* exit:{&h.on_true,&h.on_false})if(exit->set&&!exit->ret)barriers_.insert(exit->to);
        }
        // Traced calls have host callbacks, so cannot be put inside a lease.
        if(!an.cfg.trace.empty())return;
        auto cell=an.cfg.data.find("D3D_pDevice");
        auto refill=an.cfg.symbols.find("D3DDevice_MakeSpace");
        if(cell==an.cfg.data.end()||refill==an.cfg.symbols.end())return;
        for(const auto& shape:kVertexAttributeWriterShapes) {
            auto target=an.cfg.symbols.find(shape.symbol);
            if(target==an.cfg.symbols.end()||!an.functions.count(target->second))continue;
            const uint32_t va=target->second;const int64_t offset=an.img.Offset(va);
            const auto* section=an.img.SectionAt(va);
            if(offset<0||!section||uint64_t(va)+shape.code_bytes>uint64_t(section->va)+section->rsize||
               uint64_t(offset)+shape.code_bytes>an.img.file.size())continue;
            bool conflict=false;
            for(const auto& [name,other]:an.cfg.symbols)if(other==va&&name!=shape.symbol)conflict=true;
            for(const auto& [name,other]:an.cfg.data)if(other==va)conflict=true;
            for(uint32_t hook:hooks_)if(hook>=va&&uint64_t(hook)<uint64_t(va)+shape.code_bytes)conflict=true;
            if(conflict)continue;
            auto writer=RecognizeVertexAttributeWriter(
                std::span(an.img.file.data()+offset,shape.code_bytes),va,cell->second,refill->second,shape);
            if(writer)writers_.emplace(va,writer->kind);
        }
    }

    const auto& Writers() const {return writers_;}

    std::vector<VertexAttributeGroup> Find(uint32_t entry) const {
        std::vector<VertexAttributeGroup> result;
        if(writers_.empty())return result;
        VertexAttributeGroup group;uint32_t previous_end=0,count=0;
        auto finish=[&] {
            if(group.calls.size()>=2)result.push_back(std::move(group));
            group={};count=0;
        };
        for(uint32_t va:an_.Body(entry)) {
            if((previous_end&&previous_end!=va)||barriers_.count(va))finish();
            const auto* flow=an_.InsnAt(va);
            ZydisDecodedInstruction in;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if(!flow||!an_.Decode(va,in,ops)||hooks_.count(va)) {finish();previous_end=0;continue;}
            previous_end=va+in.length;
            // Overlapping decodes may target the middle of an instruction.
            // They cannot establish a single-entry producer region either.
            auto inner=barriers_.upper_bound(va);
            if(inner!=barriers_.end()&&*inner<previous_end) {finish();continue;}

            if(flow->flow==Flow::Call) {
                auto writer=writers_.find(flow->target);
                if(writer==writers_.end()||in.mnemonic!=ZYDIS_MNEMONIC_CALL||
                   in.operand_count_visible!=1||ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||
                   in.length!=5||in.operand_width!=32||in.stack_width!=32||in.address_width!=32||
                   (in.attributes&kForbiddenPrefixes)) {finish();continue;}
                if(count>=kMaxInstructions||group.calls.size()>=kMaxCalls)finish();
                if(group.calls.empty()) {group.entry=entry;group.begin=va;}
                ++count;group.end=previous_end;group.instructions=count;
                group.calls.push_back({va,flow->target,writer->second});
            } else if(flow->flow!=Flow::Normal||!BoundedPreparation(in,ops))finish();
            else if(!group.calls.empty()&&++count>=kMaxInstructions)finish();
        }
        finish();return result;
    }

    static constexpr uint32_t kMaxInstructions=256,kMaxCalls=32;
private:
    static constexpr ZydisInstructionAttributes kForbiddenPrefixes=
        ZYDIS_ATTRIB_HAS_LOCK|ZYDIS_ATTRIB_HAS_REP|ZYDIS_ATTRIB_HAS_REPE|ZYDIS_ATTRIB_HAS_REPNE;
    static bool BoundedPreparation(const ZydisDecodedInstruction& in,const ZydisDecodedOperand* ops) {
        if(in.attributes&kForbiddenPrefixes||in.stack_width!=32||in.address_width!=32)return false;
        // A whitelist excludes unknown helper calls, string loops, MMIO/port
        // instructions, synchronization, stack pivots and unbounded FP helpers.
        switch(in.mnemonic) {
        case ZYDIS_MNEMONIC_MOV:case ZYDIS_MNEMONIC_MOVZX:case ZYDIS_MNEMONIC_MOVSX:
        case ZYDIS_MNEMONIC_LEA:case ZYDIS_MNEMONIC_PUSH:
        case ZYDIS_MNEMONIC_ADD:case ZYDIS_MNEMONIC_SUB:case ZYDIS_MNEMONIC_XOR:
        case ZYDIS_MNEMONIC_AND:case ZYDIS_MNEMONIC_OR:case ZYDIS_MNEMONIC_SHL:
        case ZYDIS_MNEMONIC_SHR:case ZYDIS_MNEMONIC_SAR:case ZYDIS_MNEMONIC_IMUL:
        case ZYDIS_MNEMONIC_CMP:case ZYDIS_MNEMONIC_TEST:
        case ZYDIS_MNEMONIC_FLD:case ZYDIS_MNEMONIC_FSTP:case ZYDIS_MNEMONIC_FCHS:
        case ZYDIS_MNEMONIC_MOVSS:case ZYDIS_MNEMONIC_MOVAPS:case ZYDIS_MNEMONIC_MOVUPS:
            break;
        default:return false;
        }
        if(in.mnemonic==ZYDIS_MNEMONIC_PUSH&&in.operand_width!=32)return false;
        for(unsigned i=0;i<in.operand_count_visible;++i) {
            const auto& op=ops[i];
            if(op.type==ZYDIS_OPERAND_TYPE_REGISTER) {
                const auto reg=op.reg.value;
                const auto cls=ZydisRegisterGetClass(reg);
                const bool gpr=cls==ZYDIS_REGCLASS_GPR8||cls==ZYDIS_REGCLASS_GPR16||cls==ZYDIS_REGCLASS_GPR32;
                if(!gpr&&!(reg>=ZYDIS_REGISTER_ST0&&reg<=ZYDIS_REGISTER_ST7)&&
                   !(reg>=ZYDIS_REGISTER_XMM0&&reg<=ZYDIS_REGISTER_XMM7))return false;
            }

            if(op.type==ZYDIS_OPERAND_TYPE_MEMORY) {
                if(op.mem.segment==ZYDIS_REGISTER_FS||op.mem.segment==ZYDIS_REGISTER_GS)return false;
                if(in.mnemonic!=ZYDIS_MNEMONIC_LEA&&(op.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE)&&
                    (op.mem.base!=ZYDIS_REGISTER_ESP||op.mem.index!=ZYDIS_REGISTER_NONE||op.size>128))return false;
            }
            if(op.type==ZYDIS_OPERAND_TYPE_REGISTER&&(op.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE)&&
               ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32,op.reg.value)==ZYDIS_REGISTER_ESP) {
                if(op.reg.value!=ZYDIS_REGISTER_ESP||i!=0||
                   (in.mnemonic!=ZYDIS_MNEMONIC_ADD&&in.mnemonic!=ZYDIS_MNEMONIC_SUB)||
                   in.operand_count_visible!=2||ops[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||ops[1].imm.value.u>1024)return false;
            }
        }
        return true;
    }
    const Analysis& an_;
    std::set<uint32_t> barriers_,hooks_;
    std::map<uint32_t,VertexAttributeWriterKind> writers_;
};
} // namespace temp_recomp
