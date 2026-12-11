#pragma once
// Flags a function returns to its caller. Lifted functions keep the guest flags in
// locals, so they are lost at a ret unless stored in ctx there and read back after
// the call. Most callers never read them; a few hand-written routines do, such as the
// CRT's one-argument math entry, whose helper loads the argument and leaves ZF set
// for a NaN or infinity (sqrt branches on it after the call).
#include "analysis.h"

#include <set>
#include <vector>

namespace temp_recomp {

struct FlagReturns {
    std::set<uint32_t> rets;     // ret instructions that store the flags in ctx
    std::set<uint32_t> reloads;  // calls after which the caller reads them back
};

inline FlagReturns FindFlagReturns(const Analysis& an) {
    // the flags the lifted code keeps (AF and DF are not kept in locals)
    constexpr ZydisAccessedFlagsMask kept = ZYDIS_CPUFLAG_CF | ZYDIS_CPUFLAG_PF | ZYDIS_CPUFLAG_ZF |
                                   ZYDIS_CPUFLAG_SF | ZYDIS_CPUFLAG_OF;
    struct Site {
        uint32_t call, callee;
        uint32_t ret;  // 0: the code after the call reads the flags; else the ret it reaches first
    };
    std::vector<Site> sites;
    for (const auto& [va, insn] : an.insns_) {
        if (insn.flow != Flow::Call || !an.functions.contains(insn.target)) continue;
        // follow the code after the call, both ways at a branch, until every kept flag is written
        struct Path { uint32_t at; ZydisAccessedFlagsMask unwritten; };
        std::vector<Path> paths{{va + insn.len, kept}};
        std::set<uint32_t> seen, rets;
        bool reads = false;
        for (int budget = 64; !paths.empty() && !reads && budget > 0; --budget) {
            auto [at, unwritten] = paths.back();
            paths.pop_back();
            if (!seen.insert(at).second) continue;
            ZydisDecodedInstruction in;
            ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if (!an.Decode(at, in, ops)) continue;
            if (in.cpu_flags) {
                if (in.cpu_flags->tested & unwritten) { reads = true; break; }
                unwritten &= ~(in.cpu_flags->modified | in.cpu_flags->set_0 | in.cpu_flags->set_1 |
                               in.cpu_flags->undefined);
            }
            if (!unwritten) continue;
            const uint32_t next = at + in.length;
            const bool direct = in.operand_count_visible && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE;
            if (in.mnemonic == ZYDIS_MNEMONIC_RET) {
                rets.insert(at);
            } else if (in.meta.category == ZYDIS_CATEGORY_COND_BR) {
                if (direct) paths.push_back({uint32_t(next + ops[0].imm.value.s), unwritten});
                paths.push_back({next, unwritten});
            } else if (in.mnemonic == ZYDIS_MNEMONIC_JMP) {
                if (direct) paths.push_back({uint32_t(next + ops[0].imm.value.s), unwritten});
            } else if (in.meta.category != ZYDIS_CATEGORY_CALL && in.meta.category != ZYDIS_CATEGORY_INTERRUPT &&
                       in.meta.category != ZYDIS_CATEGORY_SYSTEM) {
                paths.push_back({next, unwritten});
            }
        }
        if (reads) sites.push_back({va, insn.target, 0});
        else for (uint32_t ret : rets) sites.push_back({va, insn.target, ret});
    }

    // A function returning flags stores them at each of its rets, and so does every
    // function it continues into, since those rets return to the same caller.
    FlagReturns out;
    std::set<uint32_t> marked;
    auto mark = [&](uint32_t function) {
        std::vector<uint32_t> work{function};
        while (!work.empty()) {
            const uint32_t entry = work.back();
            work.pop_back();
            if (!marked.insert(entry).second) continue;
            const auto body = an.Body(entry);
            const std::set<uint32_t> inside(body.begin(), body.end());
            for (uint32_t at : body) {
                const Insn* insn = an.InsnAt(at);
                if (!insn) continue;
                if (insn->flow == Flow::Ret) out.rets.insert(at);
                const uint32_t next = at + insn->len;
                const bool falls = insn->flow == Flow::Normal || insn->flow == Flow::Call ||
                                   insn->flow == Flow::CallIndirect || insn->flow == Flow::Jcc;
                for (uint32_t to : {(insn->flow == Flow::Jmp || insn->flow == Flow::Jcc) ? insn->target : 0u,
                                    falls ? next : 0u})
                    if (to && !inside.contains(to) && an.functions.contains(to)) work.push_back(to);
            }
        }
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (const Site& site : sites) {
            if (out.reloads.contains(site.call) || (site.ret && !out.rets.contains(site.ret))) continue;
            out.reloads.insert(site.call);
            mark(site.callee);
            changed = true;
        }
    }
    return out;
}

} // namespace temp_recomp
