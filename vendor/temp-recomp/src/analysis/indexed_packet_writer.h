#pragma once

#include "analysis.h"
#include <algorithm>
#include <optional>
#include <span>
#include <vector>

namespace temp_recomp {

// Decoded evidence of an older indexed primitive writer. The recognized
// stores describe packet forms and stdcall extent. They do not prove the
// helper calls, DMA publication or full side effects of the original writer.
struct IndexedPacketWriterSites {
    uint32_t begin = 0, end = 0, odd = 0;
    std::vector<uint32_t> packed;
    struct Publication {
        uint32_t begin_next, store, store_next, reserve, reserve_next;
        ZydisRegister begin_cursor, end_cursor, device, reserve_cursor, reserve_result;
    };
    std::optional<Publication> publication;
};

namespace indexed_packet_writer_detail {

struct Instruction {
    uint32_t at = 0;
    ZydisDecodedInstruction decoded{};
    ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT]{};
};

inline bool Fits(const Instruction& item, ZydisMnemonic opcode, unsigned count) {
    return item.decoded.mnemonic == opcode && item.decoded.operand_count_visible == count;
}

inline bool Next(const Instruction& left, const Instruction& right) {
    return uint64_t(left.at) + left.decoded.length == right.at;
}

inline bool Imm(const ZydisDecodedOperand& operand, uint32_t value) {
    return operand.type == ZYDIS_OPERAND_TYPE_IMMEDIATE && !operand.imm.is_relative &&
        uint32_t(operand.imm.value.u) == value;
}

inline bool Reg(const ZydisDecodedOperand& operand, ZydisRegister reg) {
    return operand.type == ZYDIS_OPERAND_TYPE_REGISTER && operand.reg.value == reg && operand.size == 32;
}

inline bool Store(const Instruction& item, int64_t displacement) {
    const auto& dest = item.operands[0];
    return Fits(item, ZYDIS_MNEMONIC_MOV, 2) && dest.type == ZYDIS_OPERAND_TYPE_MEMORY && dest.size == 32 &&
        dest.mem.base != ZYDIS_REGISTER_NONE && dest.mem.base != ZYDIS_REGISTER_EBP &&
        dest.mem.base != ZYDIS_REGISTER_ESP && dest.mem.index == ZYDIS_REGISTER_NONE &&
        dest.mem.segment == ZYDIS_REGISTER_DS && dest.mem.disp.value == displacement;
}

inline std::optional<IndexedPacketWriterSites::Publication> FindPublication(
    std::span<const Instruction> code, size_t start, size_t end) {
    // The two original begin stores are followed by a single fallthrough.
    // The close stores, cursor update and branch to the original kick are
    // recognized as one contiguous suffix. No helper is replaced.
    if (start < 6 || end + 9 >= code.size()) return {};
    const auto open = code[start].operands[0].mem.base;
    const auto cursor = code[end].operands[0].mem.base;
    const auto& flags = code[end+2];
    const auto& advance = code[end+3];
    const auto& test = code[end+4];
    const auto& commit = code[end+5];
    const auto& branch = code[end+6];
    const auto& push = code[end+7];
    const auto& kick = code[end+8];
    const auto device = commit.operands[0].mem.base;
    for (size_t i=end; i<end+9; ++i)
        if (!Next(code[i],code[i+1])) return {};
    if (!Next(code[start],code[start+1]) || !Fits(flags,ZYDIS_MNEMONIC_MOV,2) ||
        !Reg(flags.operands[0],ZYDIS_REGISTER_EAX) || cursor==ZYDIS_REGISTER_EAX ||
        flags.operands[1].type!=ZYDIS_OPERAND_TYPE_MEMORY ||
        flags.operands[1].size!=32 || flags.operands[1].mem.base!=device ||
        flags.operands[1].mem.index!=ZYDIS_REGISTER_NONE ||
        flags.operands[1].mem.segment!=ZYDIS_REGISTER_DS ||
        !Fits(advance,ZYDIS_MNEMONIC_ADD,2) || !Reg(advance.operands[0],cursor) ||
        !Imm(advance.operands[1],8) || !Fits(test,ZYDIS_MNEMONIC_TEST,2) ||
        test.operands[0].type!=ZYDIS_OPERAND_TYPE_REGISTER ||
        test.operands[0].reg.value!=ZYDIS_REGISTER_AH ||
        !Store(commit,0) || device==cursor || device==ZYDIS_REGISTER_EAX ||
        !Reg(commit.operands[1],cursor) || !Fits(branch,ZYDIS_MNEMONIC_JZ,1) ||
        !Fits(push,ZYDIS_MNEMONIC_PUSH,1) || !Imm(push.operands[0],1) ||
        !Fits(kick,ZYDIS_MNEMONIC_CALL,1)) return {};
    ZyanU64 resume = 0;
    if (!ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&branch.decoded,&branch.operands[0],branch.at,&resume)) ||
        resume!=code[end+9].at) return {};

    // The original first reservation result supplies the open cursor. Any
    // later reservation must consume the cursor stored immediately before it.
    const auto& first = code[start-6];
    const auto& bind = code[start-3];
    for (size_t i=start-6; i<start; ++i)
        if (!Next(code[i],code[i+1])) return {};
    if (!Fits(first,ZYDIS_MNEMONIC_CALL,1) || !Fits(bind,ZYDIS_MNEMONIC_MOV,2) ||
        !Reg(bind.operands[0],open) || !Reg(bind.operands[1],ZYDIS_REGISTER_EAX)) return {};
    ZyanU64 reserve_target = 0;
    if (!ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&first.decoded,&first.operands[0],first.at,&reserve_target)))
        return {};
    std::optional<IndexedPacketWriterSites::Publication> result;
    for (size_t i=start+1; i<end; ++i) {
        const auto& call = code[i];
        if (!Fits(call,ZYDIS_MNEMONIC_CALL,1)) continue;
        ZyanU64 target = 0;
        if (result || !ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&call.decoded,&call.operands[0],call.at,&target)) ||
            target!=reserve_target || !Next(code[i-1],call) || !Next(call,code[i+1]) ||
            !Store(code[i-1],0) || !Fits(code[i+1],ZYDIS_MNEMONIC_MOV,2) ||
            code[i-1].operands[1].type!=ZYDIS_OPERAND_TYPE_REGISTER ||
            code[i-1].operands[1].size!=32 || !Reg(code[i+1].operands[0],cursor) ||
            !Reg(code[i+1].operands[1],ZYDIS_REGISTER_EAX)) return {};
        result = IndexedPacketWriterSites::Publication{code[start+1].at,commit.at,branch.at,call.at,
            code[i+1].at,open,cursor,device,code[i-1].operands[1].reg.value,ZYDIS_REGISTER_EAX};
    }
    return result;
}

inline std::optional<IndexedPacketWriterSites> Match(std::span<const Instruction> code) {
    constexpr uint32_t begin_end = (1u << 18) | 0x17fcu;
    constexpr uint32_t packed = 0x40001800u;
    constexpr uint32_t single = (1u << 18) | 0x1808u;
    IndexedPacketWriterSites result;
    bool copied = false, returned = false;
    size_t open = 0, close = 0;
    for (size_t n = 0; n < code.size(); ++n) {
        const auto& at = code[n];
        const auto& dest = at.operands[0];
        const auto& source = at.operands[1];
        if (Fits(at, ZYDIS_MNEMONIC_RET, 1)) {
            if (!Imm(dest, 12)) return {};
            returned = true;
        } else if (Fits(at, ZYDIS_MNEMONIC_RET, 0)) return {};
        copied |= at.decoded.mnemonic == ZYDIS_MNEMONIC_MOVSD && (at.decoded.attributes & ZYDIS_ATTRIB_HAS_REP);

        if (Store(at, -8) && Imm(source, begin_end) && n >= 2) {
            const auto cursor = dest.mem.base;
            const auto& advance = code[n-1];
            const auto& primitive = code[n-2];
            if (!Next(primitive, advance) || !Next(advance, at) || !Fits(advance, ZYDIS_MNEMONIC_ADD, 2) ||
                !Reg(advance.operands[0], cursor) || !Imm(advance.operands[1], 8) ||
                !Store(primitive, 4) || primitive.operands[0].mem.base != cursor ||
                primitive.operands[1].type != ZYDIS_OPERAND_TYPE_REGISTER || primitive.operands[1].size != 32) continue;
            if (result.begin) return {};
            result.begin = at.at;
            open = n;
        } else if (Store(at, 0) && n+1 < code.size() && Next(at, code[n+1]) && Store(code[n+1], 4) &&
                   code[n+1].operands[0].mem.base == dest.mem.base) {
            if (Imm(source, begin_end) && Imm(code[n+1].operands[1], 0)) {
                if (result.end) return {};
                result.end = at.at;
                close = n;
            } else if (Imm(source, single) && n && Next(code[n-1], at) && Fits(code[n-1], ZYDIS_MNEMONIC_MOVZX, 2) &&
                       code[n-1].operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                       code[n-1].operands[1].type == ZYDIS_OPERAND_TYPE_MEMORY && code[n-1].operands[1].size == 16 &&
                       Reg(code[n+1].operands[1], code[n-1].operands[0].reg.value)) {
                if (result.odd) return {};
                result.odd = at.at;
            }
        }

        if (!n || !Fits(at, ZYDIS_MNEMONIC_ADD, 2) || dest.type != ZYDIS_OPERAND_TYPE_REGISTER || dest.size != 32 ||
            !Imm(source, packed) || !Next(code[n-1], at) || !Fits(code[n-1], ZYDIS_MNEMONIC_SHL, 2) ||
            !Reg(code[n-1].operands[0], dest.reg.value) || !Imm(code[n-1].operands[1], 18)) continue;
        for (size_t next = n+1; next < code.size() && next <= n+2 && Next(code[next-1],code[next]); ++next) {
            const auto& store = code[next];
            if (Store(store, 0) && Reg(store.operands[1], dest.reg.value)) {
                result.packed.push_back(store.at);
                break;
            }
            const auto& spill = store.operands[0];
            if (!Fits(store, ZYDIS_MNEMONIC_MOV, 2) || spill.type != ZYDIS_OPERAND_TYPE_MEMORY ||
                spill.mem.base != ZYDIS_REGISTER_EBP || spill.mem.index != ZYDIS_REGISTER_NONE) break;
        }
    }
    if (!result.begin || !result.end || result.begin >= result.end || !result.odd || result.odd >= result.end ||
        result.packed.empty() || !copied || !returned) return {};
    for (const auto site : result.packed)
        if (site <= result.begin || site >= result.end) return {};
    result.publication = FindPublication(code,open,close);
    return result;
}

} // namespace indexed_packet_writer_detail

inline std::optional<IndexedPacketWriterSites> FindIndexedPacketWriter(const Analysis& analysis,
                                                                      std::span<const uint32_t> body) {
    if (body.empty() || body.size() > 1024 || !std::is_sorted(body.begin(), body.end())) return {};
    std::vector<indexed_packet_writer_detail::Instruction> code;
    code.reserve(body.size());
    for (const auto at : body) {
        auto& item = code.emplace_back();
        item.at = at;
        if (!analysis.Decode(at, item.decoded, item.operands)) return {};
    }
    return indexed_packet_writer_detail::Match(code);
}

} // namespace temp_recomp
