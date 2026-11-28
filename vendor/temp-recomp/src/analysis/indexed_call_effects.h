#pragma once

#include "bound_leaf_code_source.h"

namespace temp_recomp {

struct IndexedStackCallEffect {
    uint32_t site, callee, argument_prefix;
    std::array<uint32_t, 4> arguments;
    std::vector<uint32_t> closure;
    size_t indirect_invocations;
    uint32_t return_pop;
    int64_t stack_write_begin, stack_write_end;
};

inline std::optional<IndexedStackCallEffect> ProveIndexedStackCall(
    PreparationClosureSource& source, const std::vector<uint32_t>& body, size_t call_index) {
    const auto& a = source.a;
    const auto site = body.at(call_index);
    const auto& node = a.insns_.at(site);
    if (node.flow != Flow::Call || a.cfg.hooks.contains(site) ||
        a.nonlocal_calls.contains(site) || !a.functions.contains(node.target))
        return {};
    const auto callee = a.Body(node.target);
    if (callee.size() > 256 ||
        std::none_of(callee.begin(), callee.end(), [&](uint32_t pc) {
            return a.insns_.at(pc).flow == Flow::CallIndirect;
        }))
        return {};

    // The four arguments must be staged on one ordinary path. Decode the
    // intervening instructions too so they cannot overwrite an argument.
    size_t first = call_index;
    unsigned pushes = 0;
    while (first && call_index - first < 12 && pushes < 4) {
        const uint32_t next = body[first];
        if (a.functions.contains(next) || a.continuations.contains(next) ||
            source.incoming.contains(next))
            return {};
        const auto pc = body[--first];
        const auto& row = a.insns_.at(pc);
        if (row.flow != Flow::Normal || uint64_t(pc) + row.len != next ||
            a.cfg.hooks.contains(pc) || a.nonlocal_calls.contains(pc))
            return {};
        ZydisDecodedInstruction decoded;
        ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
        if (!a.Decode(pc, decoded, operands)) return {};
        pushes += decoded.mnemonic == ZYDIS_MNEMONIC_PUSH;
    }
    if (pushes != 4) return {};

    leaf_effect_detail::Machine prefix;
    const auto bytes = BoundLeafCodeBytes(a, body[first], site);
    const auto staged = prefix.Run(bytes, body[first], {}, true);
    if (!staged || prefix.Registers()[4] != LeafValue{4, -16} ||
        std::any_of(staged->accesses.begin(), staged->accesses.end(), [](const LeafAccess& access) {
            return access.write && access.address.root != 4;
        }))
        return {};

    std::array<LeafValue, 4> parameters;
    std::array<uint32_t, 4> arguments;
    for (unsigned i = 0; i < parameters.size(); ++i) {
        parameters[i] = prefix.PeekStack(-16 + 4 * int(i));
        if (parameters[i].root != -1) return {};
        arguments[i] = uint32_t(parameters[i].offset);
    }
    BoundLeafClosureAnalyzer analyzer({&source, PreparationClosureSource::Get}, 256);
    auto proof = analyzer.Analyze(node.target, parameters);
    if (!proof || proof->effects.return_pop_bytes != 16) return {};

    // A different memory root can alias caller data even when it is a known
    // absolute address. Restrict writes to the callee's private stack.
    int64_t begin = 0, end = 0;
    for (const auto& access : proof->effects.accesses) {
        if (!access.write) continue;
        if (access.address.root != 4 || access.address.offset + access.bytes > 0) return {};
        begin = std::min(begin, access.address.offset);
    }
    const auto& steps = proof->effects.instruction_offsets;
    const size_t indirect = std::count_if(steps.begin(), steps.end(), [&](uint32_t offset) {
        return a.insns_.at(node.target + offset).flow == Flow::CallIndirect;
    });
    if (!indirect) return {};
    return IndexedStackCallEffect{site, node.target, body[first], arguments, std::move(proof->closure),
                                  indirect, proof->effects.return_pop_bytes, begin, end};
}

} // namespace temp_recomp
