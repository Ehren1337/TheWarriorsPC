#pragma once
#include "analysis.h"
#include "crt_case_compare.h"

namespace temp_recomp {
inline std::optional<CrtCaseCompare> BoundCrtCaseCompare(const Analysis& analysis) {
    const auto entry = analysis.cfg.symbols.find("TEMP_CrtAsciiCompare");
    const auto locale = analysis.cfg.data.find("TEMP_CrtCompareLocale");
    if (entry == analysis.cfg.symbols.end() || !entry->second ||
        locale == analysis.cfg.data.end() || !locale->second ||
        !analysis.functions.contains(entry->second) ||
        analysis.cfg.trace.contains(entry->second)) return {};

    const auto bytes = [&](uint32_t address, uint32_t size) -> std::span<const uint8_t> {
        const auto* section = analysis.img.SectionAt(address);
        if (!section || !analysis.IsCode(address) ||
            uint64_t(address) + size > uint64_t(section->va) + section->rsize ||
            uint64_t(address) + size > uint64_t(section->va) + section->vsize) return {};
        const int64_t offset = analysis.img.Offset(address);
        const auto& file = analysis.img.file;
        if (offset < 0 || uint64_t(offset) + size > file.size()) return {};
        return std::span(file).subspan(static_cast<size_t>(offset), size);
    };
    const uint32_t address = entry->second;
    const auto wrapper = bytes(address, CrtCaseCompare::wrapper_bytes);
    if (wrapper.empty()) return {};
    const uint32_t tail = address + 14 + crt_case_detail::Word(wrapper, 10);
    const auto match = RecognizeCrtCaseCompare(
        wrapper, address, bytes(tail, CrtCaseCompare::ascii_bytes), tail);
    if (!match || match->locale != locale->second || !analysis.IsCode(match->locale_helper))
        return {};
    const auto* locale_section = analysis.img.SectionAt(match->locale);
    if (!locale_section || !(locale_section->flags & xbe::kWritable) ||
        uint64_t(match->locale) + 4 > uint64_t(locale_section->va) + locale_section->vsize)
        return {};
    return match;
}

struct CrtCaseLookupLoop {
    uint32_t entry, skip, found;
    ZydisRegister cursor, index;
    uint32_t return_address, key_offset, stride, stop;
    bool signed_limit;

    bool HasLocalRegisters() const {
        return cursor == ZYDIS_REGISTER_ESI && index == ZYDIS_REGISTER_EDI;
    }
};

// Keep the existing direct-call admission for fixed-width string tables.
inline std::optional<CrtCaseLookupLoop> RepeatedCrtCaseLookup(
    const Analysis& analysis, uint32_t call, uint32_t next) {
    const uint32_t return_address = next;
    ZydisDecodedInstruction instruction{};
    ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT]{};
    const auto take = [&](ZydisMnemonic mnemonic) {
        if (!analysis.Decode(next, instruction, operands) ||
            instruction.mnemonic != mnemonic) return false;
        next += instruction.length;
        return true;
    };
    const auto reg = [&](unsigned index, ZydisRegister expected) {
        return operands[index].type == ZYDIS_OPERAND_TYPE_REGISTER &&
            operands[index].reg.value == expected;
    };

    if (!take(ZYDIS_MNEMONIC_ADD) || !reg(0, ZYDIS_REGISTER_ESP) ||
        operands[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE ||
        operands[1].imm.value.u != 8) return {};
    if (!take(ZYDIS_MNEMONIC_TEST) || !reg(0, ZYDIS_REGISTER_EAX) ||
        !reg(1, ZYDIS_REGISTER_EAX)) return {};

    const auto* match = analysis.InsnAt(next);
    if (!match || match->flow != Flow::Jcc || !take(ZYDIS_MNEMONIC_JZ)) return {};
    if (!take(ZYDIS_MNEMONIC_ADD) || operands[0].type != ZYDIS_OPERAND_TYPE_REGISTER ||
        operands[0].size != 32 || reg(0, ZYDIS_REGISTER_ESP) ||
        operands[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE ||
        operands[1].imm.value.u == 0 || operands[1].imm.value.u > 0x7fffffffu) return {};
    const auto cursor = operands[0].reg.value;
    const auto stride = uint32_t(operands[1].imm.value.u);
    if (!take(ZYDIS_MNEMONIC_INC) || operands[0].type != ZYDIS_OPERAND_TYPE_REGISTER ||
        operands[0].size != 32 || reg(0, cursor) || reg(0, ZYDIS_REGISTER_ESP)) return {};
    const auto index = operands[0].reg.value;
    if (!take(ZYDIS_MNEMONIC_CMP) || !reg(0, cursor) ||
        operands[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE) return {};
    const auto stop = uint32_t(operands[1].imm.value.u);
    const auto* repeat = analysis.InsnAt(next);
    if (!repeat || repeat->flow != Flow::Jcc || repeat->target > call ||
        call - repeat->target > 64 || match->target < next + repeat->len ||
        !analysis.Decode(next, instruction, operands) ||
        (instruction.mnemonic != ZYDIS_MNEMONIC_JL && instruction.mnemonic != ZYDIS_MNEMONIC_JB))
        return {};
    return CrtCaseLookupLoop{repeat->target, next + repeat->len, match->target, cursor, index,
                             return_address, 0, stride, stop, instruction.mnemonic == ZYDIS_MNEMONIC_JL};
}

// Clone only the loop with two ordinary cdecl argument pushes and a direct
// jump past its success path on exhaustion. Preserve both original exits.
inline std::optional<CrtCaseLookupLoop> CrtPolicyLoop(
    const Analysis& analysis, uint32_t call, uint32_t next) {
    auto loop = RepeatedCrtCaseLookup(analysis, call, next);
    if (!loop || loop->cursor == ZYDIS_REGISTER_ECX) return {};
    const auto* skip = analysis.InsnAt(loop->skip);
    if (!skip || skip->flow != Flow::Jmp ||
        loop->skip + skip->len != loop->found || skip->target <= loop->found) return {};

    ZydisDecodedInstruction in{};
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
    uint32_t at = loop->entry;
    if (!analysis.Decode(at, in, ops) || in.mnemonic != ZYDIS_MNEMONIC_LEA ||
        ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER || ops[0].reg.value != ZYDIS_REGISTER_ECX ||
        ops[1].type != ZYDIS_OPERAND_TYPE_MEMORY || ops[1].mem.base != ZYDIS_REGISTER_ESP ||
        ops[1].mem.index != ZYDIS_REGISTER_NONE || in.address_width != 32) return {};
    at += in.length;
    loop->key_offset = uint32_t(ops[1].mem.disp.value);
    for (const auto reg : {loop->cursor, ZYDIS_REGISTER_ECX}) {
        if (!analysis.Decode(at, in, ops) || in.mnemonic != ZYDIS_MNEMONIC_PUSH ||
            ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER || ops[0].reg.value != reg ||
            ops[0].size != 32) return {};
        at += in.length;
    }
    return at == call ? loop : std::nullopt;
}
}
