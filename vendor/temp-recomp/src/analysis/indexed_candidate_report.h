#pragma once

#include "analysis.h"
#include "indexed_call_effects.h"
#include "indexed_packet_writer.h"

#include <algorithm>
#include <array>
#include <iomanip>
#include <iterator>
#include <ostream>
#include <utility>

namespace temp_recomp {
namespace indexed_candidates {

struct BodyView {
    std::vector<uint32_t> addresses;
    uint32_t fallthrough = 0;
    uint32_t preserved_entry = 0;
};

// The main candidate graph has priority. Missing descendants remain visible
// as unresolved calls in the report when the optional effect budget runs out.
inline void AddEffectBodies(const Analysis& analysis, std::set<uint32_t> frontier,
                            std::map<uint32_t, BodyView>& bodies, size_t& total,
                            size_t max_bodies, size_t max_instructions) {
    std::set<uint32_t> seen;
    for (unsigned depth = 0; depth < 3 && !frontier.empty(); ++depth) {
        std::set<uint32_t> next;
        for (auto owner : frontier) {
            if (!seen.insert(owner).second || !analysis.functions.contains(owner)) continue;
            auto body = bodies.find(owner);
            if (body == bodies.end()) {
                if (bodies.size() >= max_bodies) continue;
                BodyView view{analysis.Body(owner)};
                if (view.addresses.empty() || view.addresses.size() > max_instructions - total)
                    continue;
                total += view.addresses.size();
                body = bodies.emplace(owner, std::move(view)).first;
            }
            for (auto at : body->second.addresses) {
                const auto& node = analysis.insns_.at(at);
                if (node.flow == Flow::Call) next.insert(node.target);
            }
        }
        frontier = std::move(next);
    }
}

// Follow an ordinary fallthrough into a separately emitted entry only when
// both paths already share instructions. This view belongs to owner; the
// other entry still gets its own body and retains its original ABI.
inline BodyView FollowFallthrough(const Analysis& analysis, uint32_t owner,
                                  const std::set<uint32_t>& protected_entries,
                                  const std::multimap<uint32_t, uint32_t>& incoming) {
    BodyView view{analysis.Body(owner)};
    constexpr size_t MaxScopeInstructions = 8192;
    const auto& cfg = analysis.cfg;
    if (view.addresses.size() > MaxScopeInstructions || cfg.function_ends.contains(owner) ||
        cfg.trace.contains(owner) || analysis.seh_prologue_owners.contains(owner))
        return view;

    for (auto at : view.addresses) {
        const auto& node = analysis.insns_.at(at);
        const uint32_t next = at + node.len;
        if (node.flow != Flow::Normal || next <= at || next == owner ||
            !analysis.functions.contains(next) || protected_entries.contains(next) ||
            incoming.contains(next) || cfg.hooks.contains(at) || cfg.hooks.contains(next) ||
            cfg.function_ends.contains(next) || analysis.continuations.contains(next) ||
            analysis.nonlocal_calls.contains(at) || analysis.seh_prologue_owners.contains(next))
            continue;

        const auto suffix = analysis.Body(next);
        if (suffix.size() > MaxScopeInstructions ||
            !std::any_of(suffix.begin(), suffix.end(), [&](uint32_t address) {
                return std::binary_search(view.addresses.begin(), view.addresses.end(), address);
            }))
            continue;

        BodyView joined{{}, at, next};
        std::set_union(view.addresses.begin(), view.addresses.end(), suffix.begin(), suffix.end(),
                       std::back_inserter(joined.addresses));
        if (joined.addresses.size() <= MaxScopeInstructions) return joined;
    }
    return view;
}

inline uint32_t Named(const std::map<std::string, uint32_t>& values, const char* name) {
    const auto it = values.find(name);
    return it == values.end() ? 0 : it->second;
}

inline int Register(ZydisRegister reg) {
    const auto full = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, reg);
    if (full < ZYDIS_REGISTER_EAX || full > ZYDIS_REGISTER_EDI) return -1;
    return int(full) - ZYDIS_REGISTER_EAX;
}

inline bool WriteInstruction(std::ostream& out, const Analysis& analysis, uint32_t at) {
    ZydisDecodedInstruction insn{};
    std::array<ZydisDecodedOperand, ZYDIS_MAX_OPERAND_COUNT> operands{};
    if (!analysis.Decode(at, insn, operands.data())) return false;
    const auto* flags = insn.cpu_flags;
    out << "{\"at\":" << at << ",\"name\":" << std::quoted(ZydisMnemonicGetString(insn.mnemonic))
        << ",\"length\":" << unsigned(insn.length) << ",\"target\":" << analysis.insns_.at(at).target
        << ",\"address_width\":" << unsigned(insn.address_width)
        << ",\"stack_width\":" << unsigned(insn.stack_width)
        << ",\"visible\":" << unsigned(insn.operand_count_visible)
        << ",\"flags_read\":" << (flags ? flags->tested : 0)
        << ",\"flags_write\":" << (flags ? (flags->modified | flags->set_0 | flags->set_1) : 0)
        << ",\"flags_undefined\":" << (flags ? flags->undefined : 0) << ",\"operands\":[";
    for (unsigned index = 0; index < insn.operand_count; ++index) {
        if (index) out << ',';
        const auto& operand = operands[index];
        out << "{\"bits\":" << operand.size
            << ",\"read\":" << bool(operand.actions & ZYDIS_OPERAND_ACTION_MASK_READ)
            << ",\"write\":" << bool(operand.actions & ZYDIS_OPERAND_ACTION_MASK_WRITE);
        switch (operand.type) {
        case ZYDIS_OPERAND_TYPE_REGISTER:
            out << ",\"kind\":\"reg\",\"reg\":" << Register(operand.reg.value)
                << ",\"name\":" << std::quoted(ZydisRegisterGetString(operand.reg.value));
            break;
        case ZYDIS_OPERAND_TYPE_MEMORY:
            out << ",\"kind\":\"mem\",\"base\":" << Register(operand.mem.base)
                << ",\"index\":" << Register(operand.mem.index)
                << ",\"scale\":" << unsigned(operand.mem.scale)
                << ",\"disp\":" << (operand.mem.disp.has_displacement ? operand.mem.disp.value : 0)
                << ",\"segment\":" << std::quoted(ZydisRegisterGetString(operand.mem.segment));
            break;
        case ZYDIS_OPERAND_TYPE_IMMEDIATE:
            out << ",\"kind\":\"imm\",\"value\":"
                << (operand.imm.is_signed ? operand.imm.value.s : int64_t(operand.imm.value.u));
            break;
        default:
            out << ",\"kind\":\"other\"";
        }
        out << '}';
    }
    out << "]}";
    return bool(out);
}

inline bool WriteBody(std::ostream& out, const Analysis& analysis, uint32_t owner,
                      const BodyView& view, const std::multimap<uint32_t, uint32_t>& incoming,
                      bool prove_calls) {
    const auto& body = view.addresses;
    const auto present = [&](uint32_t address) {
        return std::binary_search(body.begin(), body.end(), address);
    };
    std::vector<uint32_t> external, opaque, indirect_calls;
    std::vector<std::pair<uint32_t, uint32_t>> edges;
    out << "{\"owner\":" << owner << ",\"instructions\":[";
    for (auto at : body) {
        if (at != body.front()) out << ',';
        if (!WriteInstruction(out, analysis, at)) return false;
        const auto& insn = analysis.insns_.at(at);
        const auto from = incoming.equal_range(at);
        if (at != owner && (analysis.continuations.contains(at) ||
            std::any_of(from.first, from.second, [&](const auto& ref) { return !present(ref.second); })))
            external.push_back(at);
        const auto add_edge = [&](uint32_t target) {
            if (present(target)) edges.emplace_back(at, target);
            else opaque.push_back(at);
        };
        if (insn.flow == Flow::Jcc || insn.flow == Flow::Jmp) add_edge(insn.target);
        if (insn.flow == Flow::Normal || insn.flow == Flow::Jcc ||
            insn.flow == Flow::Call || insn.flow == Flow::CallIndirect)
            add_edge(at + insn.len);
        const bool intercepted = analysis.cfg.trace.contains(owner) || analysis.cfg.hooks.contains(at) ||
            analysis.nonlocal_calls.contains(at);
        if (insn.flow == Flow::CallIndirect && !intercepted) indirect_calls.push_back(at);
        if (insn.flow == Flow::JmpIndirect || insn.flow == Flow::CallIndirect ||
            insn.flow == Flow::Invalid || insn.flow == Flow::Stop ||
            intercepted)
            opaque.push_back(at);
    }
    const auto list = [&](const auto& items) {
        for (size_t index = 0; index < items.size(); ++index) {
            if (index) out << ',';
            out << items[index];
        }
    };
    out << "],\"external_entries\":[";
    list(external);
    out << "],\"opaque_sites\":[";
    list(opaque);
    out << "],\"indirect_calls\":[";
    list(indirect_calls);
    out << "],\"fallthrough_splits\":[";
    if (view.preserved_entry) out << '[' << view.fallthrough << ',' << view.preserved_entry << ']';
    out << "],\"preserved_entries\":[";
    if (view.preserved_entry) out << view.preserved_entry;
    out << "],\"edges\":[";
    for (size_t index = 0; index < edges.size(); ++index) {
        if (index) out << ',';
        out << '[' << edges[index].first << ',' << edges[index].second << ']';
    }
    out << "],\"stack_only_calls\":[";
    if (prove_calls) {
        PreparationClosureSource source{analysis, incoming};
        bool comma = false;
        for (size_t i = 0; i < body.size(); ++i) {
            if (const auto effect = ProveIndexedStackCall(source, body, i)) {
                if (std::exchange(comma, true)) out << ',';
                out << "{\"site\":" << effect->site << ",\"callee\":" << effect->callee
                    << ",\"argument_prefix\":" << effect->argument_prefix << ",\"arguments\":[";
                list(effect->arguments);
                out << "],\"closure\":[";
                list(effect->closure);
                out << "],\"indirect_invocations\":" << effect->indirect_invocations
                    << ",\"return_pop\":" << effect->return_pop << ",\"stack_write_bounds\":["
                    << effect->stack_write_begin << ',' << effect->stack_write_end << "]}";
            }
        }
    }
    out << ']';
    if (external.empty() && opaque.empty() && !view.preserved_entry) {
        if (const auto writer = FindIndexedPacketWriter(analysis, body); writer && writer->publication) {
            const auto& p = *writer->publication;
            const auto target = incoming.upper_bound(writer->end);
            if (!incoming.contains(p.begin_next) && !incoming.contains(p.reserve) &&
                !incoming.contains(p.reserve_next) && (target==incoming.end() || target->first>p.store_next)) {
                out << ",\"packet_writer\":{\"begin\":" << writer->begin << ",\"begin_next\":" << p.begin_next
                    << ",\"end\":" << writer->end << ",\"commit\":" << p.store << ",\"commit_next\":" << p.store_next
                    << ",\"reserve\":" << p.reserve << ",\"reserve_next\":" << p.reserve_next
                    << ",\"begin_cursor\":" << Register(p.begin_cursor) << ",\"end_cursor\":" << Register(p.end_cursor)
                    << ",\"device\":" << Register(p.device) << ",\"reserve_cursor\":" << Register(p.reserve_cursor)
                    << ",\"reserve_result\":" << Register(p.reserve_result) << '}';
            }
        }
    }
    out << '}';
    return bool(out);
}

} // namespace indexed_candidates

// Export a bounded candidate graph from the normal recompiler analysis.
// Shape recognition and runtime admission are separate consumers of this data.
inline bool WriteIndexedCandidateReport(std::ostream& out, const Analysis& analysis) {
    using namespace indexed_candidates;
    const auto stream = Named(analysis.cfg.symbols, "D3DDevice_SetStreamSource");
    const auto version = Named(analysis.cfg.layout, "VertexShader_RecordVersion");
    const auto fence = Named(analysis.cfg.symbols, "D3D_SetFence");
    const auto push_space = Named(analysis.cfg.symbols, "TEMP_D3DPushSpace");
    out << "{\"schema\":1,\"stream_bind\":" << stream << ",\"record_version\":" << version
        << ",\"device\":" << Named(analysis.cfg.data, "D3D_Device")
        << ",\"device_cell\":" << Named(analysis.cfg.data, "D3D_pDevice")
        << ",\"source_fence\":" << fence
        << ",\"source_kick\":" << Named(analysis.cfg.symbols, "CDevice_KickOff")
        << ",\"source_push_space\":" << push_space
        << ",\"bodies\":[";
    if (!stream || version != 3925) {
        out << "],\"complete\":true}\n";
        return bool(out);
    }
    std::map<uint32_t, BodyView> bodies, rooted;
    std::map<uint32_t, std::vector<uint32_t>> calls;
    std::multimap<uint32_t, uint32_t> incoming;
    std::set<uint32_t> protected_entries{analysis.img.entry};
    protected_entries.insert(analysis.cfg.trace.begin(), analysis.cfg.trace.end());
    for (const auto& [address, name] : analysis.cfg.functions) protected_entries.insert(address);
    for (const auto& [name, address] : analysis.cfg.symbols) protected_entries.insert(address);
    for (const auto& [at, node] : analysis.insns_) {
        if (node.flow == Flow::Call || node.flow == Flow::Jcc || node.flow == Flow::Jmp)
            incoming.emplace(node.target, at);
    }
    for (const auto& [at, table] : analysis.jump_tables)
        for (auto target : table.targets) incoming.emplace(target, at);
    for (const auto& [at, hook] : analysis.cfg.hooks)
        for (const auto* exit : {&hook.on_true, &hook.on_false})
            if (exit->set && !exit->ret) incoming.emplace(exit->to, at);
    for (auto owner : analysis.functions) {
        auto body = analysis.Body(owner);
        if (body.empty()) continue;
        auto& targets = calls[owner];
        for (auto at : body) {
            const auto& insn = analysis.insns_.at(at);
            if (insn.flow == Flow::Call) targets.push_back(insn.target);
        }
    }
    std::set<uint32_t> selected{stream}, producer_roots, producer_callees;
    const auto rooted_body = [&](uint32_t owner) -> const BodyView& {
        auto [it, inserted] = rooted.try_emplace(owner);
        if (inserted) {
            it->second = FollowFallthrough(analysis, owner, protected_entries, incoming);
            if (it->second.preserved_entry) selected.insert(it->second.preserved_entry);
        }
        return it->second;
    };
    for (const auto& [owner, targets] : calls) {
        if (targets.size() != 3) continue;
        const auto render = calls.find(targets.back());
        if (render == calls.end() || std::count(render->second.begin(), render->second.end(), stream) != 1)
            continue;
        selected.insert(owner);
        selected.insert(targets.begin(), targets.end());
        producer_roots.insert(targets[1]);
        for (auto target : targets) {
            const auto callee = calls.find(target);
            if (callee != calls.end()) selected.insert(callee->second.begin(), callee->second.end());
        }
        // Only the producer and its direct callees use the rooted view.
        // Include any calls reached through an ordinary producer fallthrough.
        for (auto at : rooted_body(targets[1]).addresses) {
            const auto& node = analysis.insns_.at(at);
            if (node.flow == Flow::Call && analysis.functions.contains(node.target)) {
                selected.insert(node.target);
                producer_callees.insert(node.target);
                rooted_body(node.target);
            }
        }
        // Acquisition and reservation helpers can take one further call
        // before the recognized SDK entry. Producer leaf bodies stay bounded.
        for (auto entry : {targets.front(), targets.back()}) {
            for (auto child : calls[entry]) {
                const auto descendants = calls.find(child);
                if (descendants != calls.end()) selected.insert(descendants->second.begin(), descendants->second.end());
            }
        }
    }
    if (const auto bind = calls.find(stream); bind != calls.end())
        selected.insert(bind->second.begin(), bind->second.end());
    // KickOff is a hardware boundary. The CPU fence writer and the ordinary
    // push-space check have separate proof from command submission.
    if (calls.contains(fence) && calls.contains(push_space)) {
        selected.insert(fence);
        selected.insert(push_space);
    }
    constexpr size_t MaxBodies = 384, MaxInstructions = 100000;
    bool complete = selected.size() <= MaxBodies;
    size_t total = 0;
    for (auto owner : selected) {
        if (!complete || !analysis.functions.contains(owner)) continue;
        auto found = rooted.find(owner);
        auto body = found != rooted.end() ? std::move(found->second) : BodyView{analysis.Body(owner)};
        if (body.addresses.empty()) continue;
        if (body.addresses.size() > MaxInstructions - total) {
            complete = false;
            break;
        }
        total += body.addresses.size();
        bodies.emplace(owner, std::move(body));
    }
    if (complete) AddEffectBodies(analysis, std::move(producer_callees), bodies, total,
                                  MaxBodies, MaxInstructions);
    bool comma = false;
    if (complete) for (const auto& [owner, body] : bodies) {
        if (std::exchange(comma, true)) out << ',';
        if (!WriteBody(out, analysis, owner, body, incoming, producer_roots.contains(owner))) return false;
    }
    out << "],\"complete\":" << (complete ? "true" : "false") << "}\n";
    return bool(out);
}

} // namespace temp_recomp
