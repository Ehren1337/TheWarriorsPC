#pragma once

#include "analysis.h"
#include "bound_leaf_closure.h"

namespace temp_recomp {

inline std::span<const uint8_t> BoundLeafCodeBytes(const Analysis& analysis, uint32_t begin, uint64_t end) {
    const auto offset = analysis.img.Offset(begin);
    const auto* section = analysis.img.SectionAt(begin);
    if (end <= begin || end - begin > 4096 || offset < 0 || !section ||
        end > uint64_t(section->va) + section->rsize ||
        uint64_t(offset) + end - begin > analysis.img.file.size())
        return {};
    return {analysis.img.file.data() + offset, size_t(end - begin)};
}

struct PreparationClosureSource {
    const Analysis& a;
    const std::multimap<uint32_t, uint32_t>& incoming;

    static std::optional<BoundLeafCode> Get(void* context, uint32_t entry) {
        auto& self = *static_cast<PreparationClosureSource*>(context);
        const auto& a = self.a;
        if (!a.functions.contains(entry) || a.cfg.trace.contains(entry) ||
            a.seh_prologue_owners.contains(entry))
            return {};
        for (const auto& [name, pc] : a.cfg.symbols)
            if (pc == entry) return {};
        auto body = a.Body(entry);
        if (body.empty() || body.front() != entry || body.size() > 256) return {};
        const auto* last = a.InsnAt(body.back());
        if (!last) return {};
        const uint64_t end = uint64_t(body.back()) + last->len;
        const auto bytes = BoundLeafCodeBytes(a, entry, end);
        if (bytes.empty()) return {};
        if (auto p = a.functions.upper_bound(entry); p != a.functions.end() && *p < end) return {};
        if (auto p = a.continuations.lower_bound(entry); p != a.continuations.end() && *p < end) return {};
        if (auto p = a.cfg.hooks.lower_bound(entry); p != a.cfg.hooks.end() && p->first < end) return {};
        for (auto p = self.incoming.upper_bound(entry); p != self.incoming.end() && p->first < end; ++p)
            if (p->second < entry || p->second >= end) return {};
        for (auto pc : body) {
            const auto* known = a.InsnAt(pc);
            ZydisDecodedInstruction decoded;
            ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if (!known || a.nonlocal_calls.contains(pc) ||
                !a.Decode(pc, decoded, ops) || known->len != decoded.length)
                return {};
        }
        return BoundLeafCode{entry, bytes, std::move(body)};
    }

    static std::optional<PreparationSpecializedLeaf> Resolve(void* context, uint32_t target,
                                                           const std::array<LeafValue, 4>& args) {
        BoundLeafClosureAnalyzer analyzer({context, Get});
        return analyzer.Analyze(target, args);
    }
};

} // namespace temp_recomp
