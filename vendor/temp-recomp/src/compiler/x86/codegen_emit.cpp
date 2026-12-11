// SPDX-License-Identifier: MIT
// From the project's modified XboxXBERecomp recompiler. See LICENSE.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "codegen.h"
#include "presentation_setup_regions.h"
#include "surface_lock_binding.h"
#include "semaphore_callback_binding.h"
#include "uniform_stack_metadata.h"
#include "local_x87_functions.h"
#include "packed_vertex_batch_recognition.h"
#include "resident_decimal_pair_recognition.h"
#include "resident_file_slot_recognition.h"
#include "../generated_output.h"

namespace fs = std::filesystem;

static std::string F(const char* f, ...) __attribute__((format(printf, 1, 2)));
static std::string F(const char* f, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

// rewriting identical files would force a full rebuild of the generated code
static void WriteIfChanged(const fs::path& p, const std::string& text) {
    temp_recomp::WriteGeneratedOutput(p, text);
}

namespace {

struct ByteSumLoop {
    ZydisRegister cursor, total, remaining, value;
    uint32_t resume;
};

std::optional<ByteSumLoop> RecognizeByteSumLoop(const Analysis& analysis,
                                                const std::vector<uint32_t>& body, size_t first) {
    constexpr std::array mnemonics{ZYDIS_MNEMONIC_MOVZX, ZYDIS_MNEMONIC_ADD, ZYDIS_MNEMONIC_INC,
                                   ZYDIS_MNEMONIC_DEC, ZYDIS_MNEMONIC_JNZ};
    const auto* branch = analysis.InsnAt(body[first + 4]);
    if (!branch || branch->flow != Flow::Jcc || branch->target != body[first]) return std::nullopt;
    const auto* previous = analysis.InsnAt(body[first - 1]);
    if (!previous || (previous->flow != Flow::Normal && previous->flow != Flow::Jcc) ||
        uint64_t(body[first - 1]) + previous->len != body[first]) return std::nullopt;

    const auto general_register = [](ZydisRegister reg) {
        return reg >= ZYDIS_REGISTER_EAX && reg <= ZYDIS_REGISTER_EDI && reg != ZYDIS_REGISTER_ESP;
    };
    std::array<ZydisRegister, 4> registers{};
    for (size_t index = 0; index < mnemonics.size(); ++index) {
        ZydisDecodedInstruction instruction;
        ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
        const uint32_t at = body[first + index];
        if (!analysis.Decode(at, instruction, operands) || instruction.mnemonic != mnemonics[index] ||
            uint64_t(at) + instruction.length != body[first + index + 1] || instruction.address_width != 32 ||
            (instruction.attributes & (ZYDIS_ATTRIB_HAS_SEGMENT | ZYDIS_ATTRIB_HAS_LOCK | ZYDIS_ATTRIB_HAS_REP |
                                       ZYDIS_ATTRIB_HAS_REPE | ZYDIS_ATTRIB_HAS_REPNE))) return std::nullopt;
        if (index == 4) continue;
        if (instruction.operand_count_visible != (index < 2 ? 2 : 1) ||
            operands[0].type != ZYDIS_OPERAND_TYPE_REGISTER || !general_register(operands[0].reg.value))
            return std::nullopt;
        const auto reg = operands[0].reg.value;
        if (index == 0) {
            if (operands[1].type != ZYDIS_OPERAND_TYPE_MEMORY || operands[1].size != 8 ||
                !general_register(operands[1].mem.base) || operands[1].mem.index != ZYDIS_REGISTER_NONE ||
                (operands[1].mem.disp.has_displacement && operands[1].mem.disp.value != 0)) return std::nullopt;
            registers[0] = operands[1].mem.base;
            registers[3] = reg;
        } else if (index == 1) {
            if (operands[1].type != ZYDIS_OPERAND_TYPE_REGISTER || operands[1].reg.value != registers[3])
                return std::nullopt;
            registers[1] = reg;
        } else if (index == 2) {
            if (reg != registers[0]) return std::nullopt;
        } else {
            registers[2] = reg;
        }
    }
    auto distinct = registers;
    std::sort(distinct.begin(), distinct.end());
    if (std::adjacent_find(distinct.begin(), distinct.end()) != distinct.end()) return std::nullopt;
    return ByteSumLoop{registers[0], registers[1], registers[2], registers[3], body[first + 5]};
}

} // namespace

std::string CodeGen::EmitFunction(uint32_t entry) {
    entry_ = entry;
    pending_.valid = false;
    std::vector<uint32_t> body = an_.Body(entry);
    bool observes_constants=false;
    body_set_.clear();
    body_set_.insert(body.begin(), body.end());
    labels_.clear();
    // branch targets need labels, collect them before emitting so the peephole never spans one
    std::set<uint32_t> targets;
    for (uint32_t va : body) {
        const Insn* in = an_.InsnAt(va);
        if (!in) continue;
        if (in->flow == Flow::Jcc || in->flow == Flow::Jmp) targets.insert(in->target);
        if (in->flow == Flow::JmpIndirect) {
            auto jt = an_.jump_tables.find(va);
            if (jt != an_.jump_tables.end()) targets.insert(jt->second.targets.begin(), jt->second.targets.end());
        }
    }
    for (size_t i = 0; i < body.size(); i++) {
        const Insn* in = an_.InsnAt(body[i]);
        if (!in) continue;
        uint32_t next = body[i] + in->len;
        bool falls = in->flow == Flow::Normal || in->flow == Flow::Call || in->flow == Flow::CallIndirect || in->flow == Flow::Jcc;
        if (falls && (i + 1 >= body.size() || body[i + 1] != next)) targets.insert(next);
    }
    if (!an_.cfg.hooks.empty()) {
        ret_bytes_ = RetBytes(body);
        for (uint32_t va : body)
            for (auto [it, e] = an_.cfg.hooks.equal_range(va); it != e; ++it)
                for (auto* x : {&it->second.on_true, &it->second.on_false})
                    if (x->set && !x->ret) targets.insert(x->to);
    }
    primitive_calls_.clear();primitive_prepared_calls_.clear();std::map<uint32_t,size_t>primitive_starts;std::set<uint32_t>primitive_ends;
    for(size_t j=0;j<primitive_regions_.size();++j)if(primitive_regions_[j].entry==entry){const auto&r=primitive_regions_[j];
        primitive_starts[r.begin]=j;primitive_ends.insert(r.end);const bool prepared=temp_recomp::PrimitiveCallsCanPrepare(r);
        for(auto&s:r.schedules)for(auto c:s){primitive_calls_.emplace(c.call,c.kind);if(prepared){
            auto[it,inserted]=primitive_prepared_calls_.emplace(c.call,j);
            if(!inserted&&it->second!=j)throw std::runtime_error("Overlapping native primitive call proof owners");
        }}}
    gather_calls_.clear();gather_prepared_calls_.clear();std::map<uint32_t,size_t>gather_starts,gather_checkpoints;std::set<uint32_t>gather_ends;
    for(size_t j=0;j<gather_regions_.size();++j)if(gather_regions_[j].entry==entry){const auto&r=gather_regions_[j].effects;
        const auto prepared=temp_recomp::GatherPreparedCallSites(r);
        gather_starts[r.begin]=j;gather_ends.insert(r.end);
        for(const auto&p:r.paths){auto[point,inserted]=gather_checkpoints.emplace(p.checkpoint.pc,j);if(!inserted&&point->second!=j)throw std::runtime_error("Overlapping native gather checkpoint owners");
            for(auto c:p.calls){gather_calls_.emplace(c.writer.call,c.writer.kind);if(prepared.count(c.writer.call)){
                auto[owner,added]=gather_prepared_calls_.emplace(c.writer.call,j);if(!added&&owner->second!=j)throw std::runtime_error("Overlapping native gather call owners");
            }}
        }
    }
    std::set<uint32_t> batch_starts,batch_ends;
    std::map<uint32_t,uint32_t> batch_planned_calls;
    if(attribute_groups_)for(const auto& group:attribute_groups_->Find(entry)) {
        bool enclosed=false;for(const auto&r:primitive_regions_)if(r.entry==entry&&group.begin<r.end&&r.begin<group.end)enclosed=true;
        for(const auto&r:gather_regions_)if(r.entry==entry&&group.begin<r.effects.end&&r.effects.begin<group.end)enclosed=true;
        if(enclosed)continue;
        auto inside=targets.upper_bound(group.begin);
        if(inside!=targets.end()&&*inside<group.end)continue;
        batch_starts.insert(group.begin);batch_ends.insert(group.end);
        batch_planned_calls[group.begin]=uint32_t(group.calls.size());
        ++attribute_batch_count_;
    }
    const auto presentation_tails=presentation_regions_?presentation_regions_->Find(entry):std::vector<temp_recomp::PresentationSetupTail>{};
    std::map<uint32_t,temp_recomp::PresentationSetupTail> presentation_starts;
    std::set<uint32_t> presentation_ends,presentation_stores;
    for(const auto& tail:presentation_tails){
        auto target=targets.upper_bound(tail.begin);
        if(target!=targets.end()&&*target<tail.end)continue;
        presentation_starts.emplace(tail.begin,tail);presentation_ends.insert(tail.end);
        for(uint32_t at:body)if(at>=tail.begin+temp_recomp::PresentationSetupTail::packet_begin&&at<tail.begin+temp_recomp::PresentationSetupTail::packet_end)presentation_stores.insert(at);
        ++presentation_setup_count_;
    }
    preparation_calls_.clear();
    std::map<uint32_t,size_t> preparation_starts;std::set<uint32_t>preparation_ends;
    for(size_t j=0;j<preparation_regions_.size();++j)if(preparation_regions_[j].owner==entry){
        const auto&r=preparation_regions_[j].effects;preparation_starts[r.begin]=j;preparation_ends.insert(r.end);
        const auto writer=an_.cfg.symbols.find("TEMP_InlineVertexConstantWriter");
        if(writer==an_.cfg.symbols.end())throw std::runtime_error("Native preparation writer binding missing");
        for(const auto&u:r.uploads){auto[it,inserted]=preparation_calls_.emplace(u.call,writer->second);
            if(!inserted&&it->second!=writer->second)throw std::runtime_error("Conflicting native preparation call targets");}
    }
    std::map<uint32_t,uint32_t> jump_returns;
    for(auto at:body)if(auto it=an_.nonlocal_calls.find(at);it!=an_.nonlocal_calls.end())jump_returns.emplace(*it);
    const auto device_regions=device_io_regions_->Find(entry);
    struct IoSite {unsigned kind;uint32_t owner;};
    std::map<uint32_t,IoSite>device_sites;
    for(const auto&r:device_regions){
        if(r.kind==temp_recomp::NativeIoKind::Poll){
            ++native_device_polls_;for(auto offset:{0u,6u,12u,20u})device_sites.emplace(r.begin+offset,IoSite{offset,r.begin});
        }else if(r.kind==temp_recomp::NativeIoKind::Cache){
            ++native_cache_requests_;for(auto offset:{5u,17u,29u})device_sites.emplace(r.begin+offset,IoSite{offset+100,r.begin});
        }else if(r.kind==temp_recomp::NativeIoKind::Clock){
            ++native_hdtv_clocks_;for(auto offset:{0u,6u,17u})device_sites.emplace(r.begin+offset,IoSite{offset+300,r.begin});
        }else{
            ++native_framebuffer_stores_;device_sites.emplace(r.begin,IoSite{200,r.begin});
        }
    }
    const auto local_x87=an_.cfg.native_local_x87&&device_regions.empty()&&primitive_starts.empty()&&
        gather_starts.empty()&&preparation_starts.empty()&&presentation_starts.empty()&&batch_starts.empty()&&
        jump_returns.empty()?temp_recomp::LocalX87Function(an_,entry,body):std::nullopt;
    local_x87_=bool(local_x87);
    bool uses_audio_clock=false, uses_movie_wait=false, calls_movie_predicate=false, calls_frame_predicate=false, waits_presented_frame=false;
    const auto decimal=decimal_prefixes_.find(entry);
    const bool folds_decimal=decimal!=decimal_prefixes_.end();
    const auto product = decimal_products_.find(entry);
    const bool folds_product = product != decimal_products_.end();
    const auto plain_decimal = plain_decimals_.find(entry);
    const bool converts_decimal = plain_decimal != plain_decimals_.end();
    const auto inflate = inflate_tokens_.find(entry);
    const auto crc = crc32_.find(entry);
    const auto quantization = signed_vertex_quantization_.find(entry);
    const auto remainder = unit_remainders_.find(entry);
    const auto has_site_effect = [&](uint32_t at) {
        return indexed_source_sites_.contains(at) || constant_header_sites_.contains(at) ||
            stack_uniform_direct24_calls_.contains(at) || stack_source_calls_.contains(at) ||
            MovieOperation(at) != MovieOp::None || PresentThrottleCall(at) || memory_poll_regions_->Publish(at) ||
            (polling_regions_ && (polling_regions_->Wait(at) || polling_regions_->Publish(at)));
    };
    using FieldGroup = temp_recomp::BufferedFieldGroup;
    std::map<uint32_t, temp_recomp::BufferedFieldReader> field_groups;
    const bool can_fold_calls = !converts_decimal && !local_x87 && primitive_starts.empty() &&
        gather_starts.empty() && preparation_starts.empty() && presentation_starts.empty() &&
        batch_starts.empty() && device_regions.empty() && jump_returns.empty();
    const bool native_inflate_table = inflate_table_builders_.contains(entry) && can_fold_calls &&
        std::none_of(body.begin(), body.end(), has_site_effect);
    const auto decoder = control_word_decoders_.find(entry);
    const bool native_control_words = decoder != control_word_decoders_.end() && can_fold_calls &&
        std::none_of(body.begin(), body.end(), has_site_effect);
    const temp_recomp::PackedVertexBatchPlan* packed_batch = nullptr;
    for (const auto& item : packed_vertex_batches_) {
        if (!can_fold_calls) break;
        const auto& plan = item.second;
        if (!body_set_.contains(plan.begin) || !body_set_.contains(plan.resume) ||
            !temp_recomp::packed_vertex_batch_detail::OwnedInstructions(
                an_, body, plan.begin, plan.resume - plan.begin))
            continue;
        const auto first = std::lower_bound(body.begin(), body.end(), plan.begin);
        const auto last = std::lower_bound(first, body.end(), plan.resume);
        if (std::any_of(first, last, has_site_effect)) continue;
        if (packed_batch) {
            packed_batch = nullptr;
            break;
        }
        packed_batch = &plan;
    }
    if (can_fold_calls) {
        for (const auto& [start, reader] : buffered_field_groups_) {
            if (!body_set_.contains(start)) continue;
            const uint32_t end = start + FieldGroup::bytes;
            uint32_t at = start;
            while (at < end + FieldGroup::next_flags_bytes && body_set_.contains(at) &&
                   (at >= end || !has_site_effect(at))) {
                // The recognizer proved each instruction and its length across this span.
                at += an_.InsnAt(at)->len;
            }
            if (at != end + FieldGroup::next_flags_bytes) continue;
            field_groups.emplace(start, reader);
            targets.insert(end);
        }
    }
    using QuantizationRun = temp_recomp::SignedVertexQuantizationRun;
    std::optional<QuantizationRun> quantization_run;
    std::optional<temp_recomp::SignedVertexColorCalls> quantization_colors;
    if (!signed_vertex_quantization_.empty() && can_fold_calls) {
        const std::span<const uint32_t> sites(body);
        for (size_t i = 0; i < sites.size(); ++i) {
            const auto* insn = an_.InsnAt(sites[i]);
            if (!insn || insn->flow != Flow::Call || !signed_vertex_quantization_.contains(insn->target))
                continue;
            const auto run = temp_recomp::RecognizeSignedVertexQuantizationRun(an_, sites.subspan(i), insn->target);
            if (!run) continue;
            const auto end = run->start + QuantizationRun::bytes;
            const auto later = std::lower_bound(sites.begin() + i, sites.end(), end);
            const auto can_group = [&](auto first, uint32_t start) {
                const auto label = targets.upper_bound(start);
                if (label != targets.end() && *label < end) return false;
                return std::none_of(first, later, [&](uint32_t at) {
                    return indexed_source_sites_.contains(at) || stack_uniform_direct24_calls_.contains(at) ||
                        stack_source_calls_.contains(at) || MovieOperation(at) != MovieOp::None || PresentThrottleCall(at) ||
                        memory_poll_regions_->Publish(at) || (polling_regions_ &&
                            (polling_regions_->Wait(at) || polling_regions_->Publish(at)));
                });
            };
            if (!can_group(sites.begin() + i, run->start)) continue;
            quantization_run = run;
            const auto callee = signed_vertex_quantization_.at(run->target).callee;
            const auto colors = temp_recomp::RecognizeSignedVertexColorCalls(an_, *run, callee);
            if (colors) {
                const auto first = std::lower_bound(sites.begin(), sites.begin() + i, colors->first);
                if (sites.begin() + i - first == 9 && *first == colors->first &&
                    first[4] == colors->second && can_group(first, colors->first))
                    quantization_colors = colors;
            }
            break;
        }
    }
    std::optional<temp_recomp::CrtCaseLookupLoop> crt_loop;
    if (crt_case_compare_ && can_fold_calls && !folds_decimal && !folds_product &&
        inflate == inflate_tokens_.end() && !native_inflate_table && crc == crc32_.end() &&
        quantization == signed_vertex_quantization_.end() && remainder == unit_remainders_.end() &&
        field_groups.empty() && !quantization_run &&
        !an_.speculative_gap_entries.contains(entry) && !an_.cfg.trace.contains(entry)) {
        for (const uint32_t at : body) {
            const auto* call = an_.InsnAt(at);
            if (!call || call->flow != Flow::Call || call->target != crt_case_compare_->entry)
                continue;
            const auto loop = temp_recomp::CrtPolicyLoop(an_, at, at + call->len);
            if (!loop || loop->entry == entry || !body_set_.contains(loop->found) ||
                !body_set_.contains(an_.InsnAt(loop->skip)->target))
                continue;
            const auto interior_target = targets.upper_bound(loop->entry);
            if (interior_target != targets.end() && *interior_target < loop->found) continue;
            uint32_t pc = loop->entry;
            while (pc < loop->found && body_set_.contains(pc) &&
                   !has_site_effect(pc) && !an_.cfg.hooks.contains(pc)) {
                const auto* instruction = an_.InsnAt(pc);
                if (!instruction || !instruction->len) break;
                pc += instruction->len;
            }
            if (pc != loop->found) continue;
            if (crt_loop) {
                // Limit code growth to one independently recognized loop per function.
                crt_loop.reset();
                break;
            }
            crt_loop = loop;
        }
    }
    const bool can_copy_x87 = can_fold_calls && !crt_loop && !packed_batch && !quantization_run &&
        !folds_decimal && !folds_product && inflate == inflate_tokens_.end();
    std::map<uint32_t, ByteSumLoop> byte_sum_loops;
    if (can_copy_x87 && !an_.cfg.trace.contains(entry)) {
        for (size_t first = 1; first + 5 < body.size(); ++first) {
            const auto loop = RecognizeByteSumLoop(an_, body, first);
            if (!loop) continue;
            const auto has_special_behavior = [&](uint32_t at) {
                return has_site_effect(at) || an_.cfg.hooks.contains(at) || an_.continuations.contains(at);
            };
            if (std::any_of(body.begin() + first, body.begin() + first + 5, has_special_behavior)) continue;
            byte_sum_loops.emplace(body[first], *loop);
            targets.insert(loop->resume);
        }
    }
    x87_float_copies_ = {};
    if (an_.cfg.native_x87_float_copies && can_copy_x87 && targets.empty() &&
        field_groups.empty() && !an_.cfg.trace.contains(entry) &&
        !an_.seh_prologue_owners.contains(entry)) {
        auto copies = PlanX87FloatCopies(entry, body);
        if (!copies.stores.empty() && std::none_of(body.begin(), body.end(), has_site_effect))
            x87_float_copies_ = std::move(copies);
    }
    body_.clear();
    if (body.empty()) Line(F("\tx86_trap(ctx, 0x%X, \"function was not decoded\");", entry));
    for (size_t i = 0; i < body.size(); i++) {
        uint32_t va = body[i];
        using Decimal = temp_recomp::DecimalCoefficientRoutine;
        const bool normalize_decimal = va == entry + Decimal::normalization_entry;
        if (folds_decimal && (va == entry + Decimal::first_digit || normalize_decimal)) {
            const auto& plan=decimal->second;
            // Emit before the initial entry, outside the loop back edge.
            Line("\t{ static const bool fold_decimal = true");
            for (uint32_t helper : {plan.entry,plan.shift,plan.add,plan.add_word})
                Line(F("\t    && x86_native_identity_%s()",FuncName(helper).c_str()));
            Line(normalize_decimal
                ? "\t  ; if (fold_decimal) kernel::TryFoldStackDecimalNormalization(ctx, base); }"
                : "\t  ; if (fold_decimal) kernel::TryFoldStackDecimalPrefix(ctx, base); }");
        }
        if (folds_product && va == entry + temp_recomp::DecimalProductRoutine::first_column) {
            const auto& plan = product->second;
            Line("\t{ static const bool fold_product = kernel::NativeDecimalProductEnabled()");
            for (uint32_t helper : {plan.entry, plan.add, plan.left, plan.right})
                Line(F("\t    && x86_native_identity_%s()", FuncName(helper).c_str()));
            Line("\t  ; if (fold_product) kernel::TryFoldStackDecimalProduct(ctx, base); }");
        }
        using Inflate = temp_recomp::InflateTokensRoutine;
        if (inflate != inflate_tokens_.end() && va == entry + Inflate::first_symbol) {
            Line(F("\t{ static const bool native_inflate = kernel::NativeInflateTokensEnabled()"
                   " && x86_native_identity_%s();", FuncName(entry).c_str()));
            Line(F("\t  if (native_inflate && kernel::TryFoldInflateTokens%s(ctx, base, 0x%Xu))"
                   " goto loc_%08X; }", inflate->second.input_in_ebp ? "<true>" : "",
                   inflate->second.masks, entry + inflate->second.next_symbol_check));
        }
        // A register-root scope starts before its back-edge label. A loop
        // goto must reuse the admitted owner, never reconstruct it each vertex.
        if(auto p=primitive_starts.find(va);p!=primitive_starts.end()&&primitive_regions_[p->second].source_from_register)
            Line(F("\t{ d3d::NativePrimitiveScope native_primitive_scope(ctx,base,image_native_primitive_regions[%zu]);",p->second));
        if(auto p=gather_starts.find(va);p!=gather_starts.end()){
            if(gather_regions_[p->second].effects.frame_inputs_invariant)
                Line(F("\t{ d3d::NativeGatherPrimitiveScope native_gather_scope(ctx,base,image_native_gather_regions[%zu],image_gather_body_%zu);",p->second,p->second));
            else Line(F("\t{ d3d::NativeGatherPrimitiveScope native_gather_scope(ctx,base,image_native_gather_regions[%zu]);",p->second));
        }
        if (crt_loop && va == crt_loop->entry) {
            Line("#ifdef TEMP_RECOMP_NATIVE_CRT_INLINE");
            if (crt_loop->HasLocalRegisters()) {
                Line("#ifdef TEMP_RECOMP_LINK_NATIVE_CRT_LOCAL_LOOKUP");
                Line(F("\tif (temp_recomp::GuestCrtPolicyIsPublishedNative()) goto crt_local_%08X;", va));
                Line("#else");
            }
            Line(F("\tif (temp_recomp::GuestCrtPolicyIsPublishedNative()) goto crt_native_%08X;", va));
            if (crt_loop->HasLocalRegisters())
                Line("#endif");
            Line("#endif");
        }
        if (packed_batch && va == packed_batch->head) {
            const auto symbol = F("packed_vertex_batch_%08X", entry);
            Line("#if defined(_WIN32) && TEMP_RECOMP_GUEST_EXECUTION_TRACKING && TEMP_RECOMP_NATIVE_PACKED_VERTEX_BATCHES");
            Line(F("\tif (%s_enabled() && kernel::TryPackNativeVertexBatch(ctx, base, %s)) {",
                   symbol.c_str(), symbol.c_str()));
            Line("\t    ca = cb = ctx.eax; cf = of = sf = 0; zf = pf = 1;");
            Line(F("\t    goto loc_%08X;", packed_batch->resume));
            Line("\t}");
            Line("#endif");
            pending_.valid = false;
        }
        if (const auto loop = byte_sum_loops.find(va); loop != byte_sum_loops.end()) {
            const auto& sum = loop->second;
            // The original back edge and alternate entries target the label
            // below, so a declined optimization checks the backing only once.
            Line(F("\tif (kernel::TryNativeByteSum(base, %s, %s, %s, %s, cf)) {",
                   RegRead(sum.cursor).c_str(), RegRead(sum.total).c_str(),
                   RegRead(sum.remaining).c_str(), RegRead(sum.value).c_str()));
            Line(F("\t    of = sf = 0; zf = pf = 1; goto loc_%08X;", sum.resume));
            Line("\t}");
        }
        const bool control_word_group = native_control_words &&
            va == entry + temp_recomp::ControlWordDecoder::first_group;
        if (control_word_group) {
            Line("#if TEMP_RECOMP_NATIVE_CONTROL_WORD_DECODER");
            Line("\tif (native_control_words || kernel::TraceControlWordDecoder()) control_word_run.Begin(ctx.esi, ctx.ecx);");
            Line("#endif");
        }
        if ((targets.count(va) && va != entry) || (va == entry && body.front() != entry)) {
            Line(F("loc_%08X:", va));
            pending_.valid = false;
        }
        if (control_word_group) {
            const auto& d = decoder->second;
            using Decoder = temp_recomp::ControlWordDecoder;
            Line("#if TEMP_RECOMP_NATIVE_CONTROL_WORD_DECODER");
            Line(F("\tif (native_control_words && control_word_run.Advance(ctx, base,"
                   " {0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu})) {",
                   d.slot, d.buffers, d.cursor, d.allowance, d.window_units,
                   entry + Decoder::literal_return, entry + Decoder::match_return));
            Line("\t    ca = cb = ctx.eax; cf = of = sf = 0; zf = pf = 1;");
            Line("\t}");
            Line("#endif");
            pending_.valid = false;
        }
        if (const auto group = field_groups.find(va); group != field_groups.end()) {
            const auto& reader = group->second;
            const auto end = va + FieldGroup::bytes;
            Line(F("\tif (native_buffered_fields && dispatch::Find(0x%Xu) == &%s &&\n"
                   "\t    kernel::TryReadNativeBufferedFields(ctx, base, {0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu})) goto loc_%08X;",
                   reader.entry, FuncName(reader.entry).c_str(), reader.entry, reader.inner_return,
                   va + FieldGroup::narrow_return, end, end));
            pending_.valid = false;
        }
        if(auto point=gather_checkpoints.find(va);point!=gather_checkpoints.end())Line(F("\tif(native_gather_scope.Active())native_gather_scope.IndexStatic<image_gather_checkpoint_%zu_%u>(ctx,base);",point->second,va));
        if(auto found=presentation_starts.find(va);found!=presentation_starts.end())
            Line(F("\t{ d3d::NativePresentationSetup native_presentation_setup(ctx.esi,ctx.eax,ctx.esp,%uu);",found->second.count_offset));
        if(batch_starts.count(va))Line(F("\t{ d3d::NativeAttributeBatch native_attribute_batch(0x%Xu, %uu);",va,batch_planned_calls.at(va)));
        if(auto p=primitive_starts.find(va);p!=primitive_starts.end()&&!primitive_regions_[p->second].source_from_register)Line(F("\t{ d3d::NativePrimitiveScope native_primitive_scope(ctx,base,image_native_primitive_regions[%zu]);",p->second));
        if(auto p=preparation_starts.find(va);p!=preparation_starts.end())Line(F("\t{ d3d::NativePreparationScope native_preparation_scope(ctx,base,image_native_preparation_regions[%zu]);",p->second));
        const auto* polling_wait=polling_regions_?polling_regions_->Wait(va):nullptr;
        const auto* polling_publish=polling_regions_?polling_regions_->Publish(va):nullptr;
        if(polling_wait){
            polling_partition_words_.insert(polling_wait->consumer);++polling_waits_;
            Line(F("\t{ kernel::PollingDelayScope polling_delay(native_poll_word_%08X,base+0x%Xu,ctx.ecx);",polling_wait->consumer,polling_wait->consumer));
        }
        if (!an_.cfg.hooks.empty()) EmitHooks(va, false);
        const Insn* info = an_.InsnAt(va);
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!info || info->flow == Flow::Invalid || !an_.Decode(va, in, ops)) {
            Line(F("\tx86_trap(ctx, 0x%X, \"undecodable instruction\");", va));
            pending_.valid = false;
            continue;
        }
        Line("\t// " + F("%08X ", va) + Text(va, in, ops));
        uint32_t next_body = i + 1 < body.size() ? body[i + 1] : 0;
        // The second instruction must have no alternate entry or separate
        // host observation before it can consume the first instruction's bits.
        if (can_copy_x87 && !x87_float_copies_.loads.contains(va) && in.mnemonic == ZYDIS_MNEMONIC_FLD &&
            info->flow == Flow::Normal && next_body > va && va + in.length == next_body &&
            i + 2 < body.size() && !targets.contains(next_body) && !an_.functions.contains(next_body) &&
            !has_site_effect(va) && !has_site_effect(next_body) &&
            !an_.cfg.hooks.contains(va) && !an_.cfg.hooks.contains(next_body) &&
            EmitX87FloatCopy(in, ops, next_body, body[i + 2])) {
            ++i;
            continue;
        }
        if(presentation_stores.count(va))Line("\t// Native host presentation already owns this sequence; no source packet store.");
        else if(const auto word=memory_poll_regions_->Publish(va)){
            if(polling_publish)throw std::runtime_error("Conflicting source polling publication");
            memory_poll_partition_words_.insert(word);
            Line(F("\t{ kernel::PublishMemoryPoll(native_mem_poll_word_%08X,base+0x%Xu,%s); }",word,word,Read(ops[1],"").c_str()));
        }
        else if(polling_publish){
            polling_partition_words_.insert(polling_publish->consumer);++polling_publications_;
            Line(F("\t{ kernel::PublishPollingCursor(native_poll_word_%08X,base+0x%Xu,ctx.edx); }",polling_publish->consumer,polling_publish->consumer));
        }
        else {
            if(jump_returns.count(va))Line(F("\tx86_jump_sp_%08X = ctx.esp;",va));
            if(an_.coroutine_points.contains(va))Line(F("\tx86_coroutine_point(ctx, 0x%Xu);",jump_returns.at(va)));
            native_io_read_.clear();native_io_write_.clear();
            if(auto site=device_sites.find(va);site!=device_sites.end()){
                const auto name=F("native_device_poll_%08X",site->second.owner);
                switch(site->second.kind){
                case 0:
                    Line(F("\t%s=d3d::ReadNativeDeviceProgress(ctx.edx);",name.c_str()));
                    native_io_read_="0xfd000000u";break;
                case 6:native_io_read_="uint32_t("+name+".submitted)";break;
                case 12:native_io_read_="uint32_t("+name+".completed)";break;
                case 20:native_io_read_="uint32_t("+name+".busy)";break;
                case 105:case 129:native_io_read_="d3d::NativeCacheRequestStatus(ctx.eax)";break;
                case 117:native_io_write_="([&](uint32_t request){d3d::CompleteNativeCacheRequest(ctx.eax,request);})";break;
                case 200:native_io_write_="d3d::PresentFramebufferOffset";break;
                case 300:native_io_write_="([&](uint32_t word){d3d::NativeHdtvClock(ctx.ecx,word);})";break;
                case 306:native_io_read_="d3d::NativeHdtvClockLatch(ctx.ecx)";break;
                case 317:native_io_write_="([&](uint32_t latch){d3d::SetNativeHdtvClockLatch(ctx.ecx,latch);})";break;
                }
            }
            const auto source_offset=an_.img.Offset(va);
            if(native_io_read_.empty()&&source_offset>=0&&
               uint64_t(source_offset)+in.length<=an_.img.file.size()&&
               temp_recomp::NativeAudioSampleLoad(std::span(an_.img.file).subspan(size_t(source_offset),in.length))){
                native_io_read_="audio::SampleTime()";uses_audio_clock=true;
            }
            const auto movie=MovieOperation(va);
            uses_movie_wait |= movie!=MovieOp::None;
            calls_movie_predicate |= movie==MovieOp::Retry;
            calls_frame_predicate |= movie==MovieOp::FrameRetry;
            if (PresentThrottleCall(va)) {
                // The original delay call and counter comparison follow unchanged.
                using Throttle = temp_recomp::PresentThrottle;
                waits_presented_frame = true;
                Line(F("\t{ static const bool present_wait = x86_native_identity_%s() && x86_native_identity_%s();",
                       FuncName(present_throttle_->present).c_str(), FuncName(present_throttle_->delay).c_str()));
                Line(F("\t  if (present_wait) kernel::WaitForPresentedFrame("
                       "(const volatile uint32_t*)(base + (uint32_t)(ctx.esi + 0x%Xu)),"
                       " (const volatile uint32_t*)(base + (uint32_t)(ctx.esi + 0x%Xu)), %uu); }",
                       Throttle::displayed, Throttle::submitted, Throttle::limit));
            }
            switch (movie) {
            case MovieOp::FrameCompare:
                Line("\tif (auto* pass = kernel::NativeFrameWaitScope::Observe(ctx))"
                     " pass->Compare(ctx.ecx, ctx.eax, temp_recomp::MovieFrameWaitPass::Clock::now());");
                break;
            case MovieOp::Refuse:
                Line("\tif (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx)) pass->Refuse();");
                break;
            case MovieOp::AudioGuard:
                Line("\tif (ctx.eax) if (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx)) pass->Refuse();");
                break;
            case MovieOp::AudioStart:
                Line("\tif (ctx.eax) if (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx)) pass->AudioStart(ctx.eax);");
                break;
            case MovieOp::AudioClock:
                Line("\tif (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx); pass && pass->ExpectsAudioCursor())"
                     " pass->AudioClockStart(temp_recomp::MovieWaitPass::Clock::now());");
                break;
            case MovieOp::AudioRecovery:
                Line("\tif (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx)) pass->ObserveAudioRecovery(ctx.ecx, ctx.edx);");
                break;
            case MovieOp::AudioFill:
                Line("\tif (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx)) pass->ObserveAudioFill(ctx.edx);");
                break;
            case MovieOp::AudioEmptyPrevious:
                Line("\tif (!ctx.ecx) if (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx)) pass->ObserveNoAudioRefill();");
                break;
            case MovieOp::AudioEmptyAvailable:
                Line("\tif (!ctx.eax) if (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx)) pass->ObserveNoAudioRefill();");
                break;
            case MovieOp::Compare:
                Line("\tif (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx))"
                     " pass->Compare(ctx.ecx, ctx.eax, temp_recomp::MovieWaitPass::Clock::now());");
                break;
            case MovieOp::IdleStore:
                Line("\tif (auto* pass = kernel::NativeMovieWaitScope::Observe(ctx))"
                     " pass->ObserveStore(X86_MEM32(ctx.esi + 0x44u), ctx.eax);");
                break;
            default: break;
            }
            if(local_x87&&info->flow==Flow::Call)Line("\tx86_local_x87.BeforeCall();");
            if (converts_decimal && va == entry + temp_recomp::PlainDecimalCall::call_offset &&
                !preparation_calls_.contains(va) && !gather_calls_.contains(va) &&
                !primitive_calls_.contains(va) && !stack_uniform_direct24_calls_.contains(va) &&
                !stack_source_calls_.contains(va)) {
                const auto& call = plain_decimal->second;
                Line("\t{ static const bool native_decimal = kernel::NativePlainDecimalEnabled()");
                Line(F("\t    && x86_native_identity_%s()", FuncName(entry).c_str()));
                for (const auto& original : call.originals)
                    Line(F("\t    && x86_native_identity_%s()", FuncName(original.first).c_str()));
                const uint32_t return_address = va + info->len;
                Line(F("\t  ; X86_PUSH32(0x%Xu);", return_address));
                Line(F("\t  if (!native_decimal || !kernel::TryNativePlainDecimal<&plain_decimal_%08X>(ctx,base,plain_decimal_%08X,0x%Xu))",
                    entry, entry, return_address));
                Line(F("\t      %s(ctx,base); }", FuncName(call.converter).c_str()));
                pending_.valid = false;
            } else if (quantization_run && ((quantization_colors &&
                       (va == quantization_colors->first || va == quantization_colors->second)) ||
                       va == quantization_run->start ||
                       va == quantization_run->start + QuantizationRun::second ||
                       va == quantization_run->start + QuantizationRun::third)) {
                const auto target = quantization_run->target;
                const auto& original = signed_vertex_quantization_.at(target);
                const auto start = quantization_colors ? quantization_colors->first : quantization_run->start;
                if (va == start) {
                    Line("\t{ static const bool native_quantization_run = kernel::NativeSignedVertexQuantizationEnabled()");
                    Line(F("\t    && x86_native_identity_%s() && x86_native_identity_%s();",
                        FuncName(target).c_str(), FuncName(original.callee).c_str()));
                    Line("\t  kernel::SignedVertexQuantizationStack quantizer_stack(native_quantization_run, ctx, base);");
                }
                if (va < quantization_run->start) {
                    Line(F("\tX86_PUSH32(0x%Xu); if (!quantizer_stack.TryTruncate(ctx, base)) %s(ctx, base);",
                        va + info->len, FuncName(original.callee).c_str()));
                } else {
                    Line(F("\tX86_PUSH32(0x%Xu); if (!quantizer_stack.Try(ctx, base, 0x%Xu)) %s(ctx, base);",
                        va + info->len, original.continuation, FuncName(target).c_str()));
                }
                if (va == quantization_run->start + QuantizationRun::third) Line("\t}");
                pending_.valid = false;
            } else {
                EmitInsn(va, in, ops, next_body);
            }
            if(local_x87&&info->flow==Flow::Call)Line("\tx86_local_x87.Reload();");
            if(constant_header_sites_.count(va)&&native_io_write_.empty()){
                // Observe only after the original store has executed. Normal
                // builds erase this macro,including argument evaluation.
                Line(F("\tTEMP_XBE_CONSTANT_STORE(0x%Xu, %s, %s);",va,AddrExpr(ops[0]).c_str(),Read(ops[1],"").c_str()));
                emitted_constant_stores_.insert(va);observes_constants=true;
            }
            native_io_read_.clear();native_io_write_.clear();
        }
        if(polling_wait)Line("\t} // native polling delay scope");
        if(gather_ends.count(va+in.length))Line("\t} // native gather scope");
        if(primitive_ends.count(va+in.length))Line("\t} // native primitive scope");
        if(preparation_ends.count(va+in.length))Line("\t} // native preparation scope");
        if (!an_.cfg.hooks.empty()) EmitHooks(va, true);
        if(batch_ends.count(va+in.length))Line("\t} // native attribute batch");
        if(presentation_ends.count(va+in.length))Line("\t} // native presentation setup");
        bool falls = info->flow == Flow::Normal || info->flow == Flow::Call || info->flow == Flow::CallIndirect ||
                     info->flow == Flow::Jcc;
        uint32_t next = va + info->len;
        if (falls && next_body != next) {
            if (an_.InsnAt(next) || an_.functions.count(next))
                Line("\t" + Target(next));
            else
                Line(F("\tx86_trap(ctx, 0x%X, \"fell off decoded code\");", next));
        }
        if (crt_loop && va == crt_loop->skip) {
            Line("#ifdef TEMP_RECOMP_NATIVE_CRT_INLINE");
            if (crt_loop->HasLocalRegisters()) {
                Line("#ifdef TEMP_RECOMP_LINK_NATIVE_CRT_LOCAL_LOOKUP");
                Line(F("crt_local_%08X:", crt_loop->entry));
                Line(F("\t{ const auto lookup_exit = temp_recomp::RunLocalCrtLookup<0x%Xu, __imp__%s,"
                       " temp_recomp::CrtLocalLookupPlan{0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, %s}>(ctx, base);",
                       crt_case_compare_->locale, FuncName(crt_case_compare_->entry).c_str(),
                       crt_loop->key_offset, crt_loop->return_address, crt_loop->stride, crt_loop->stop,
                       crt_loop->signed_limit ? "true" : "false"));
                Line("\t  if (lookup_exit == temp_recomp::CrtLookupExit::Found) {");
                Line("\t      ca = cb = ctx.eax; cf = of = sf = 0; zf = pf = 1;");
                Line(F("\t      goto loc_%08X;", crt_loop->found));
                Line("\t  }");
                Line("\t  if (lookup_exit == temp_recomp::CrtLookupExit::Exhausted) {");
                Line(F("\t      ca = ctx.esi; cb = 0x%Xu;", crt_loop->stop));
                Line("\t      const uint32_t difference = ca - cb;");
                Line("\t      cf = ca < cb; of = ((ca ^ cb) & (ca ^ difference)) >> 31;");
                Line("\t      zf = difference == 0; sf = difference >> 31; pf = X86_PARITY(difference);");
                Line(F("\t      goto loc_%08X;", an_.InsnAt(crt_loop->skip)->target));
                Line("\t  }");
                Line("\t}");
                Line("#endif");
            }
            Line(F("crt_native_%08X:", crt_loop->entry));
            pending_.valid = false;
            for (uint32_t pc = crt_loop->entry; pc < crt_loop->found;) {
                ZydisDecodedInstruction instruction{};
                ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT]{};
                if (!an_.Decode(pc, instruction, operands))
                    throw std::logic_error("Previously decoded CRT lookup instruction disappeared");
                const uint32_t following = pc + instruction.length;
                Line("\t// " + F("%08X ", pc) + Text(pc, instruction, operands));
                EmitInsn(pc, instruction, operands, following, crt_loop->entry);
                pc = following;
            }
            pending_.valid = false;
            Line("#endif");
        }
    }
    // a function that registers an SEH frame (mov fs:[0], ...) may be where a C++ catch resumes: the CRT's jump to
    // the continuation throws X86Resume, caught by the innermost such frame whose stack holds the resume esp
    bool seh = an_.seh_prologue_owners.count(entry) != 0;
    for (uint32_t va : body) {
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (an_.Decode(va, in, ops) && in.mnemonic == ZYDIS_MNEMONIC_MOV && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
            ops[0].mem.segment == ZYDIS_REGISTER_FS && ops[0].mem.base == ZYDIS_REGISTER_NONE &&
            ops[0].mem.index == ZYDIS_REGISTER_NONE && ops[0].mem.disp.value == 0)
            seh = true;
    }
    std::string out;
    if (packed_batch) {
        const auto& plan = *packed_batch;
        const auto& remainder = plan.remainder;
        out += "#if defined(_WIN32) && TEMP_RECOMP_GUEST_EXECUTION_TRACKING && TEMP_RECOMP_NATIVE_PACKED_VERTEX_BATCHES\n"
               "#include \"kernel/native_packed_vertex_batch.h\"\n"
               "#include \"guest_dispatch.h\"\n";
        const auto identities = {plan.vertex, plan.uv, plan.normal, plan.truncate, plan.remainder_entry,
                                 remainder.classifier, remainder.status, remainder.leaf};
        for (const auto address : identities)
            out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(address).c_str());
        const auto symbol = F("packed_vertex_batch_%08X", entry);
        out += F("static constexpr kernel::PackedVertexBatchBindings %s{\n"
                 "    0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu,\n"
                 "    {0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu}};\n",
                 symbol.c_str(), plan.vertex, plan.call_return, plan.normal_return, plan.truncate_return,
                 plan.uv_return, plan.uv_truncate_return, plan.scale, plan.zero, plan.one,
                 remainder.descriptor, remainder.classes, remainder.save_mode, remainder.status_mode,
                 remainder.leaf, remainder.tail + 44);
        out += F("static bool %s_enabled() {\n"
                 "    static const bool enabled = kernel::NativePackedVertexBatchesEnabled()",
                 symbol.c_str());
        for (const auto address : identities)
            out += F("\n        && x86_native_identity_%s()", FuncName(address).c_str());
        for (const auto address : {plan.vertex, remainder.leaf})
            out += F("\n        && dispatch::Find(0x%Xu) == &%s", address, FuncName(address).c_str());
        out += ";\n    return enabled;\n}\n#endif\n";
    }
    if(an_.cfg.native_x87_arithmetic)out+="#include \"cpu/local_x87_stack.h\"\n";
    if(uses_audio_clock)out+="#include \"audio/audio.h\"\n";
    if(uses_movie_wait)out+="#include \"kernel/native_movie_wait.h\"\n";
    if(waits_presented_frame){
        out+="#include \"kernel/presented_frame_wait.h\"\n";
        for(const auto original:{present_throttle_->present,present_throttle_->delay})
            out+=F("extern \"C\" bool x86_native_identity_%s();\n",FuncName(original).c_str());
    }
    if (folds_decimal || folds_product) out += "#include \"kernel/native_decimal.h\"\n";
    if (inflate != inflate_tokens_.end()) {
        out += "#include \"kernel/native_inflate_tokens.h\"\n";
        out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(entry).c_str());
    }
    if (native_inflate_table) {
        out += "#if defined(_WIN32) && TEMP_RECOMP_GUEST_EXECUTION_TRACKING && TEMP_RECOMP_NATIVE_INFLATE_TABLES\n"
               "#include \"kernel/native_inflate_table.h\"\n";
        out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(entry).c_str());
        out += "#endif\n";
    }
    if (crc != crc32_.end()) {
        out += "#ifdef TEMP_RECOMP_LINK_NATIVE_CRC32\n"
               "#include \"kernel/native_crc32.h\"\n";
        out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(entry).c_str());
        out += "#endif\n";
    }
    if (quantization != signed_vertex_quantization_.end()) {
        out += "#include \"kernel/native_signed_vertex_quantization.h\"\n";
        for (const uint32_t original : {entry, quantization->second.callee})
            out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(original).c_str());
        out += F("static const bool signed_vertex_quantization_%08X = kernel::NativeSignedVertexQuantizationEnabled()"
                 " && x86_native_identity_%s() && x86_native_identity_%s();\n", entry,
                 FuncName(entry).c_str(), FuncName(quantization->second.callee).c_str());
    }
    if (quantization_run) {
        const auto target = quantization_run->target;
        out += "#include \"kernel/native_signed_vertex_quantization.h\"\n";
        for (const uint32_t original : {target, signed_vertex_quantization_.at(target).callee})
            out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(original).c_str());
    }
    if (!field_groups.empty()) {
        const auto& reader = field_groups.begin()->second;
        out += "#include \"kernel/native_buffered_field_read.h\"\n";
        for (const auto original : {reader.entry, reader.reader})
            out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(original).c_str());
    }
    if (native_control_words) {
        out += "#if TEMP_RECOMP_NATIVE_CONTROL_WORD_DECODER\n"
               "#include \"kernel/native_control_word_decoder.h\"\n";
        for (const auto original : {entry, decoder->second.reader})
            out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(original).c_str());
        out += "#endif\n";
    }
    if (remainder != unit_remainders_.end()) {
        const auto& plan = remainder->second;
        out += "#include \"kernel/native_unit_remainder.h\"\n";
        for (const auto original : {entry, plan.classifier, plan.status, plan.leaf})
            out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(original).c_str());
    }
    if (folds_decimal) {
        const auto& plan=decimal->second;
        for (uint32_t helper : {plan.entry,plan.shift,plan.add,plan.add_word})
            out+=F("extern \"C\" bool x86_native_identity_%s();\n",FuncName(helper).c_str());
    }
    if (folds_product) {
        const auto& plan = product->second;
        for (uint32_t helper : {plan.entry, plan.add, plan.left, plan.right})
            out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(helper).c_str());
    }
    if (converts_decimal) {
        const auto& call = plain_decimal->second;
        out += "#include \"kernel/native_plain_decimal.h\"\n";
        out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(entry).c_str());
        for (const auto& original : call.originals)
            out += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(original.first).c_str());
        out += F("static constexpr kernel::PlainDecimalImage plain_decimal_%08X{\n"
                 "    0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu,\n",
            entry,call.locale,call.point,call.ctype,call.classification,call.format,
            call.positive,call.negative,call.jump);
        for (const auto [address, size] : {std::pair{call.classification,call.classification_bytes},
                std::pair{call.format,call.format_bytes},std::pair{call.positive,call.powers_bytes},
                std::pair{call.negative,call.powers_bytes},std::pair{call.jump,call.jump_bytes}}) {
            out += "    {";
            size_t i = 0;
            for (const auto byte : temp_recomp::plain_decimal_detail::Data(an_.img,address,size)) {
                if (i++ % 16 == 0) out += "\n        ";
                out += F("0x%02X,", unsigned(byte));
            }
            out += "\n    },\n";
        }
        out += "};\n";
    }
    if(calls_movie_predicate) {
        for (const auto target : movie_wait_->originals)
            out+=F("extern \"C\" bool x86_native_identity_%s();\n",FuncName(target).c_str());
        if (movie_wait_->audio_ring)
            out+=F("extern \"C\" bool x86_native_identity_%s();\n",FuncName(movie_wait_->audio_ring->entry).c_str());
    }
    if(calls_frame_predicate)
        for (const auto target : movie_frame_wait_->originals)
            out+=F("extern \"C\" bool x86_native_identity_%s();\n",FuncName(target).c_str());
    if(!byte_sum_loops.empty())out+="#include \"kernel/native_byte_sum.h\"\n";
    if(observes_constants)out+="#include \"core/profile.h\"\n";
    if(!device_regions.empty())out+="#include \"xdk/native_device_status.h\"\n";
    if(local_x87){
        out+="#include \"cpu/local_x87_stack.h\"\n";
        for(const auto*macro:{"X87_ST","x87_push","x87_pop","x87_status"})out+=F("#pragma push_macro(\"%s\")\n#undef %s\n",macro,macro);
        out+="#define X87_ST(i) x86_local_x87.St(i)\n#define x87_push(c,v) x86_local_x87.Push(v)\n#define x87_pop(c) x86_local_x87.Pop()\n#define x87_status(c) x86_local_x87.Status()\n";
        std::fprintf(stderr,"native local x87 %08X: %u decoded floating operations;direct-call synchronization\n",entry,*local_x87);
    }
    if (crt_inline_byte_writers_.contains(entry))
        out += "#if defined(_WIN32) && defined(__clang__)\n__attribute__((always_inline))\n#endif\n";
    out += F("X86_FUNC(__imp__%s) {\n", FuncName(entry).c_str());
    out += F("#ifdef TEMP_RECOMP_PROFILE_GUEST_FUNCTIONS\n"
             "\ttemp_recomp::GuestFunctionObservation guest_function_observation(0x%Xu);\n"
             "#endif\n", entry);
    if (const auto writer = crt_buffered_writers_.find(entry); writer != crt_buffered_writers_.end()) {
        out += "#if defined(_WIN32) && defined(__clang__)\n";
        for (const auto target : writer->second) {
            const auto name = FuncName(target);
            out += F("\tstatic const bool crt_direct_byte_writer_%08X = x86_linked_function_equal(&%s, &__imp__%s);\n",
                     target, name.c_str(), name.c_str());
        }
        out += "#endif\n";
    }
    if (native_inflate_table) {
        out += "#if defined(_WIN32) && TEMP_RECOMP_GUEST_EXECUTION_TRACKING && TEMP_RECOMP_NATIVE_INFLATE_TABLES\n";
        out += F("\tstatic const bool native_table = kernel::NativeInflateTablesEnabled() && "
                 "x86_native_identity_%s();\n", FuncName(entry).c_str());
        out += "\tif (native_table && kernel::TryNativeInflateTable(ctx, base)) return;\n#endif\n";
    }
    if (crc != crc32_.end()) {
        out += "#ifdef TEMP_RECOMP_LINK_NATIVE_CRC32\n";
        out += F("\tstatic const bool native_crc32 = x86_native_identity_%s();\n",
                 FuncName(entry).c_str());
        out += F("\tif (native_crc32 && kernel::TryNativeCrc32(ctx, base, 0x%Xu)) return;\n",
                 crc->second.table);
        out += "#endif\n";
    }
    if (remainder != unit_remainders_.end()) {
        const auto& plan = remainder->second;
        out += "\tstatic const bool native_remainder = kernel::NativeUnitRemainderEnabled()\n";
        for (const auto original : {entry, plan.classifier, plan.status, plan.leaf})
            out += F("\t    && x86_native_identity_%s()\n", FuncName(original).c_str());
        out += F("\t    && dispatch::Find(0x%Xu) == &%s;\n", plan.leaf, FuncName(plan.leaf).c_str());
        out += F("\tif (native_remainder && kernel::TryNativeUnitRemainder(ctx, base,"
                 " {0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu, 0x%Xu})) return;\n", plan.descriptor,
                 plan.classes, plan.save_mode, plan.status_mode, plan.leaf, plan.tail + 44);
    }
    if (quantization != signed_vertex_quantization_.end()) {
        out += F("\tif (signed_vertex_quantization_%08X &&"
                 " kernel::TrySignedVertexQuantization(ctx, base, 0x%Xu)) return;\n",
                 entry, quantization->second.continuation);
    }
    if(local_x87)out+="\tX86LocalX87Stack x86_local_x87(ctx);\n";
    if (!field_groups.empty()) {
        const auto& reader = field_groups.begin()->second;
        out += F("\tstatic const bool native_buffered_fields =\n"
                 "\t    x86_native_identity_%s() && x86_native_identity_%s();\n",
                 FuncName(reader.entry).c_str(), FuncName(reader.reader).c_str());
    }
    if (native_control_words) {
        out += "#if TEMP_RECOMP_NATIVE_CONTROL_WORD_DECODER\n";
        out += F("\tstatic const bool native_control_words = kernel::ControlWordDecoderEnabled()"
                 " && x86_native_identity_%s() && x86_native_identity_%s();\n",
                 FuncName(entry).c_str(), FuncName(decoder->second.reader).c_str());
        out += "\tkernel::ControlWordDecoderRun control_word_run;\n#endif\n";
    }
    for(auto[call,target]:jump_returns)out+=F("\tuint32_t x86_jump_sp_%08X = 0;\n",call);
    if (seh) out += "\tconst uint32_t x86_frame = ctx.esp;\n";
    if(seh||!jump_returns.empty())out+="\ttry {\n";
    out += "\tX86_LOAD_FLAGS();\n\tuint32_t ca = 0, cb = 0;\n\t(void)ca; (void)cb;\n";
    for(const auto&r:device_regions)if(r.kind==temp_recomp::NativeIoKind::Poll)
        out+=F("\tgpu::DeviceProgress native_device_poll_%08X{};\n",r.begin);
    // code below the entry (a shared tail reached by a jump) is emitted first, so enter by label
    bool entry_first = !body.empty() && body.front() == entry;
    if (!entry_first) out += F("\tgoto loc_%08X;\n", entry);
    if (labels_.count(entry) && entry_first) out += F("loc_%08X:;\n", entry);
    out += body_;
    if(seh||!jump_returns.empty()){
        if(!jump_returns.empty()){
            out+="\t} catch (const X86Resume& first) {\n\t\tX86Resume r=first;\n\t\tfor (;;) {\n\t\tconst bool own_jump = false";
            for(auto[call,target]:jump_returns)out+=F(" || (r.target == 0x%Xu && x86_jump_sp_%08X && r.esp == x86_jump_sp_%08X)",target,call,call);
            out+=";\n";
            out+=seh?"\t\tif (!own_jump && r.esp >= x86_frame) throw r;\n":"\t\tif (!own_jump) throw r;\n";
            out+="\t\ttry { x86_resume(ctx,base,r); break; } catch (const X86Resume& next) { r=next; }\n\t\t}\n\t}\n";
        }else out+="\t} catch (const X86Resume& r) {\n\t\tif (r.esp >= x86_frame) throw;\n\t\tx86_resume(ctx, base, r);\n\t}\n";
    }
    out += "}\n";
    if(local_x87)for(const auto*macro:{"x87_status","x87_pop","x87_push","X87_ST"})out+=F("#pragma pop_macro(\"%s\")\n",macro);
    if(preparation_helpers_.count(entry)||callback_identity_entries_.count(entry)) {
        out += F("X86_NATIVE_DEFAULT_FUNC(%s, __imp__%s)\n",FuncName(entry).c_str(),FuncName(entry).c_str());
        out += F("extern \"C\" bool x86_native_identity_%s(){return x86_linked_function_equal(&%s,&__native_default_%s);}\n\n",FuncName(entry).c_str(),FuncName(entry).c_str(),FuncName(entry).c_str());
    }
    else if (an_.cfg.trace.count(entry))
        out += F("X86_TRACED_FUNC(%s, __imp__%s, 0x%XU)\n\n", FuncName(entry).c_str(), FuncName(entry).c_str(), entry);
    else  // weak, so a host function of the same name replaces it
        out += F("X86_WEAK_FUNC(%s, __imp__%s)\n\n", FuncName(entry).c_str(), FuncName(entry).c_str());
    return out;
}

int CodeGen::RetBytes(const std::vector<uint32_t>& body) const {
    int n = -1;
    for (uint32_t va : body) {
        const Insn* i = an_.InsnAt(va);
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!i || i->flow != Flow::Ret) continue;
        if (!an_.Decode(va, in, ops)) return -1;
        int k = in.operand_count_visible && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE ? int(ops[0].imm.value.u) : 0;
        if (n >= 0 && n != k) return -1;
        n = k;
    }
    return n;
}

bool CodeGen::CheckHooks(const std::vector<uint32_t>& funcs) const {
    bool ok = true;
    auto fail = [&](const Hook& h, uint32_t f, const char* why) {
        std::fprintf(stderr, "[[hook]] %s at %08X%s: %s\n", h.call.c_str(), h.at, f ? F(" in %s", FuncName(f).c_str()).c_str() : "",
                     why);
        ok = false;
    };
    std::set<uint32_t> placed;
    for (uint32_t f : funcs) {
        std::vector<uint32_t> body = an_.Body(f);
        std::set<uint32_t> in(body.begin(), body.end());
        for (uint32_t va : body)
            for (auto [it, e] = an_.cfg.hooks.equal_range(va); it != e; ++it) {
                const Hook& h = it->second;
                Flow flow = an_.InsnAt(va)->flow;
                placed.insert(va);
                if (h.after && flow != Flow::Normal && flow != Flow::Call && flow != Flow::CallIndirect)
                    fail(h, f, "after = true on a control transfer");
                for (auto* x : {&h.on_true, &h.on_false}) {
                    if (x->ret && RetBytes(body) < 0)
                        fail(h, f, "\"ret\" needs a function with one ret form, name an address instead");
                    if (x->set && !x->ret && !in.count(x->to)) fail(h, f, "jump target is not an instruction of the function");
                }
            }
    }
    std::map<std::string, bool> kind;
    for (auto& [va, h] : an_.cfg.hooks) {
        if (!placed.count(va)) fail(h, 0, "not an instruction in a recompiled function");
        bool ident = !h.call.empty() && !std::isdigit((unsigned char)h.call[0]);
        for (char c : h.call) ident &= std::isalnum((unsigned char)c) || c == '_';
        if (!ident) fail(h, 0, "call is not an identifier");
        if (auto [k, fresh] = kind.emplace(h.call, h.Returns()); !fresh && k->second != h.Returns())
            fail(h, 0, "call used both with and without on_true/on_false");
    }
    return ok;
}

// the hook sees guest flags in ctx and may change them, so they are stored before and reloaded after
void CodeGen::EmitHooks(uint32_t va, bool after) {
    for (auto [it, e] = an_.cfg.hooks.equal_range(va); it != e; ++it) {
        const Hook& h = it->second;
        if (h.after != after) continue;
        auto leave = [&](const Hook::Exit& x) {
            if (x.ret) return F("ctx.esp += %d; return;", 4 + ret_bytes_);  // return address plus the ret n bytes
            return (x.to <= va ? std::string("X86_BARRIER(); ") : std::string()) + Target(x.to);
        };
        Line("\tX86_SAVE_FLAGS();");
        std::string reload = "cf = ctx.cf; zf = ctx.zf; sf = ctx.sf; of = ctx.of; pf = ctx.pf;";
        if (!h.Returns()) {
            Line(F("\t%s(ctx, base); %s", h.call.c_str(), reload.c_str()));
        } else {
            std::string s = F("\t{ bool hook = %s(ctx, base); %s", h.call.c_str(), reload.c_str());
            if (h.on_true.set) s += " if (hook) { " + leave(h.on_true) + " }";
            if (h.on_false.set) s += (h.on_true.set ? " else { " : " if (!hook) { ") + leave(h.on_false) + " }";
            Line(s + " }");
        }
        pending_.valid = false;
    }
}

bool CodeGen::Run() try {
    std::vector<uint32_t> funcs(an_.functions.begin(), an_.functions.end());
    std::sort(funcs.begin(), funcs.end());
    if (!an_.cfg.hooks.empty() && !CheckHooks(funcs)) return false;
    crt_case_compare_ = temp_recomp::BoundCrtCaseCompare(an_);
    flag_returns_ = temp_recomp::FindFlagReturns(an_);

    // symbols the host binds to by name; one missing from this image gets a placeholder address whose
    // recompiled body traps, so the host override still links
    std::string syms = "#pragma once\n";
    syms += F("#define IMAGE_XBE \"%s\"\n", fs::path(an_.cfg.xbe_path).filename().string().c_str());
    std::vector<uint32_t> absent;
    for (auto& [name, va] : an_.cfg.symbols) {
        uint32_t a = va ? va : 0xFFFF0000u + uint32_t(absent.size());
        if (!va) absent.push_back(a);
        syms += F("#define SYM_%s %08X\n#define HAS_%s %d\n", name.c_str(), a, name.c_str(), va ? 1 : 0);
    }
    for (auto& [name, va] : an_.cfg.data) syms += F("#define SYM_%s %08X\n#define HAS_%s %d\n", name.c_str(), va, name.c_str(), va ? 1 : 0);
    for (auto& [name, v] : an_.cfg.layout) syms += F("#define XDK_%s 0x%X\n", name.c_str(), v);
    // argument maps, one X(name, location...) row each; xdk/hle.h makes the table
    if (!an_.cfg.abi.empty()) {
        syms += "#define IMAGE_ABI(X)";
        for (auto& [name, locs] : an_.cfg.abi) {
            syms += " \\\n\tX(" + name;
            for (auto& l : locs) syms += ", " + l;
            syms += ")";
        }
        syms += "\n";
    }
    WriteIfChanged(out_ / "image_symbols.h", syms);
    // A separate header keeps automatic admission changes out of every lifted TU.
    const auto surface_lock=temp_recomp::FindNativeSurfaceLockBinding(an_);
    std::string surface_metadata="#pragma once\n";
    surface_metadata+=F("#define IMAGE_NATIVE_SURFACE_LOCK %d\n",surface_lock?1:0);
    surface_metadata+=F("#define IMAGE_NATIVE_SURFACE_FORMAT_TABLE 0x%Xu\n",surface_lock?surface_lock->format_table:0);
    WriteIfChanged(out_ / "image_native_surface_lock.h",surface_metadata);
    const auto callback_bindings=temp_recomp::FindSemaphoreCallbackBindings(an_);
    callback_identity_entries_=temp_recomp::SemaphoreCallbackEntries(callback_bindings);
    const auto movie_waits=temp_recomp::FindMovieWaitCandidates(an_);
    if (movie_waits.size()==1 && !indexed_source_sites_.contains(movie_waits.front().call)) {
        movie_wait_=movie_waits.front();
        const auto& wait=*movie_wait_;
        movie_sites_={
            {wait.call,MovieOp::Retry},
            {wait.predicate+60,MovieOp::Refuse},
            {wait.predicate+0x71,MovieOp::Refuse},
            {wait.update_clock+0x14,MovieOp::Refuse},
            {wait.audio_guard,MovieOp::AudioGuard},
            {wait.clock_compare,MovieOp::Compare},
            {wait.service_call,MovieOp::Service},
            {wait.service+54,MovieOp::Acquire},
            {wait.service+352,MovieOp::Release},
            {wait.idle_store,MovieOp::IdleStore},
            {wait.wait_import,MovieOp::WaitImport},
            {wait.release_import,MovieOp::ReleaseImport},
        };
        callback_identity_entries_.insert(wait.originals.begin(),wait.originals.end());
        if (wait.audio_ring) {
            using Ring = temp_recomp::MovieAudioRingCandidate;
            const uint32_t audio = wait.audio_ring->entry;
            movie_sites_.at(wait.audio_guard) = MovieOp::AudioStart;
            movie_sites_.emplace(wait.audio_pump + Ring::query_in_pump, MovieOp::AudioQuery);
            movie_sites_.emplace(audio + Ring::clock_call, MovieOp::AudioClock);
            movie_sites_.emplace(audio + Ring::recovery_compare, MovieOp::AudioRecovery);
            movie_sites_.emplace(audio + Ring::fill_loaded, MovieOp::AudioFill);
            movie_sites_.emplace(audio + Ring::empty_previous, MovieOp::AudioEmptyPrevious);
            movie_sites_.emplace(audio + Ring::empty_available, MovieOp::AudioEmptyAvailable);
            movie_sites_.emplace(audio + Ring::resync, MovieOp::Refuse);
            callback_identity_entries_.insert(audio);
        }
        std::fprintf(stderr,"native movie wait: one recognized retry with original guest checks\n");
    }
    const auto frame_waits=temp_recomp::FindMovieFrameWaitCandidates(an_);
    if (frame_waits.size()==1 && !indexed_source_sites_.contains(frame_waits.front().call) &&
        !movie_sites_.contains(frame_waits.front().call) && !movie_sites_.contains(frame_waits.front().compare)) {
        movie_frame_wait_=frame_waits.front();
        movie_sites_.emplace(movie_frame_wait_->call,MovieOp::FrameRetry);
        movie_sites_.emplace(movie_frame_wait_->compare,MovieOp::FrameCompare);
        callback_identity_entries_.insert(movie_frame_wait_->originals.begin(),movie_frame_wait_->originals.end());
        std::fprintf(stderr,"native movie frame wait: one recognized retry with the original frame check\n");
    }
    present_throttle_=temp_recomp::FindPresentThrottle(an_);
    if (present_throttle_) {
        callback_identity_entries_.insert({present_throttle_->present,present_throttle_->delay});
        std::fprintf(stderr,"native present throttle: waits for displayed frames in the original loop\n");
    }
    decimal_prefixes_.clear();
    decimal_products_.clear();
    plain_decimals_.clear();
    inflate_tokens_.clear();
    inflate_table_builders_.clear();
    crc32_.clear();
    signed_vertex_quantization_.clear();
    unit_remainders_.clear();
    using Decimal = temp_recomp::DecimalCoefficientRoutine;
    const auto indexed_in_body = [&](uint32_t start, uint32_t length) {
        const auto first=indexed_source_sites_.lower_bound(start);
        return first!=indexed_source_sites_.end() && first->first<start+length;
    };
    buffered_field_groups_.clear();
    control_word_decoders_.clear();
    for (const auto entry : funcs) {
        const auto plan = temp_recomp::RecognizeControlWordDecoder(an_, entry);
        if (!plan || indexed_in_body(entry, temp_recomp::ControlWordDecoder::bytes) ||
            indexed_in_body(plan->reader, temp_recomp::ControlWordDecoder::reader_bytes))
            continue;
        control_word_decoders_.emplace(entry, *plan);
        callback_identity_entries_.insert({entry, plan->reader});
    }
    if (!control_word_decoders_.empty())
        std::fprintf(stderr, "native control word groups: %zu recognized routines\n", control_word_decoders_.size());
    std::optional<temp_recomp::BufferedFieldReader> field_reader;
    for (const auto entry : funcs) {
        const auto reader = temp_recomp::RecognizeBufferedFieldReader(an_, entry);
        if (!reader) continue;
        if (field_reader) {
            // This call sequence takes its reader through a guest vtable.
            // A single shape match supplies the linked identity to check.
            field_reader.reset();
            break;
        }
        field_reader = *reader;
    }
    if (field_reader &&
        !indexed_in_body(field_reader->entry, temp_recomp::BufferedFieldReader::wrapper_bytes) &&
        !indexed_in_body(field_reader->reader, temp_recomp::BufferedFieldReader::reader_bytes)) {
        for (const auto& [at, insn] : an_.insns_)
            if (insn.len == 7 && temp_recomp::RecognizeBufferedFieldGroup(an_, at))
                buffered_field_groups_.emplace(at, *field_reader);
        if (!buffered_field_groups_.empty())
            callback_identity_entries_.insert({field_reader->entry, field_reader->reader});
    }
    for (uint32_t entry : funcs) {
        const auto plan=temp_recomp::RecognizeDecimalCoefficient(an_,entry);
        if (!plan || indexed_in_body(entry,Decimal::coefficient_bytes) ||
            indexed_in_body(plan->shift,Decimal::shift_bytes) ||
            indexed_in_body(plan->add,Decimal::add_bytes) ||
            indexed_in_body(plan->add_word,Decimal::word_bytes))
            continue;
        decimal_prefixes_.emplace(entry,*plan);
        callback_identity_entries_.insert({entry,plan->shift,plan->add,plan->add_word});
    }
    using Product = temp_recomp::DecimalProductRoutine;
    for (uint32_t entry : funcs) {
        const auto plan = temp_recomp::RecognizeDecimalProduct(an_, entry);
        if (!plan || indexed_in_body(entry, Product::product_bytes) || indexed_in_body(plan->add, Product::add_bytes) ||
            indexed_in_body(plan->left, Product::left_bytes) || indexed_in_body(plan->right, Product::right_bytes))
            continue;
        decimal_products_.emplace(entry, *plan);
        callback_identity_entries_.insert({entry, plan->add, plan->left, plan->right});
    }
    if (!decimal_prefixes_.empty())
        std::fprintf(stderr,"native decimal prefix: %zu recognized routines; runtime opt-in\n",
                     decimal_prefixes_.size());
    if (!decimal_products_.empty())
        std::fprintf(stderr, "native decimal product: %zu recognized routines\n", decimal_products_.size());
    for (const uint32_t entry : funcs) {
        const auto call = temp_recomp::RecognizePlainDecimalCall(an_, entry);
        if (!call || indexed_in_body(entry,call->caller_bytes) ||
            std::any_of(call->originals.begin(),call->originals.end(),[&](const auto& original) {
                return indexed_in_body(original.first,original.second);
            })) continue;
        plain_decimals_.emplace(entry,*call);
        callback_identity_entries_.insert(entry);
        for (const auto& original : call->originals) callback_identity_entries_.insert(original.first);
    }
    if (!plain_decimals_.empty())
        std::fprintf(stderr, "native plain decimal: %zu recognized CRT calls\n", plain_decimals_.size());
    for (const uint32_t entry : funcs) {
        const auto plan = temp_recomp::RecognizeInflateTokensRoutine(an_, entry);
        if (!plan || indexed_in_body(entry, plan->bytes)) continue;
        inflate_tokens_.emplace(entry, *plan);
        callback_identity_entries_.insert(entry);
    }
    if (!inflate_tokens_.empty())
        std::fprintf(stderr, "native inflate tokens: %zu recognized routines\n", inflate_tokens_.size());
    for (uint32_t entry : funcs) {
        if (!temp_recomp::RecognizeInflateTableBuilder(an_, entry) ||
            indexed_in_body(entry, temp_recomp::inflate_table_builder_bytes))
            continue;
        inflate_table_builders_.insert(entry);
        callback_identity_entries_.insert(entry);
    }
    for (const uint32_t entry : funcs) {
        const auto plan = temp_recomp::RecognizeCrc32(an_, entry);
        if (!plan || indexed_in_body(entry, plan->bytes)) continue;
        crc32_.emplace(entry, *plan);
        callback_identity_entries_.insert(entry);
    }
    if (!crc32_.empty())
        std::fprintf(stderr, "native CRC32: %zu recognized routines\n", crc32_.size());
    // The exact scratch-state contract was checked against the standard x87
    // emitter. Alternate x87 emitters retain their own implementation.
    if (!an_.cfg.native_local_x87 && !an_.cfg.native_x87_arithmetic) {
        for (const uint32_t entry : funcs) {
            const auto plan = temp_recomp::RecognizeSignedVertexQuantization(an_, entry);
            if (!plan || indexed_in_body(entry, plan->bytes) ||
                indexed_in_body(plan->callee, plan->callee_bytes)) continue;
            signed_vertex_quantization_.emplace(entry, *plan);
            callback_identity_entries_.insert({entry, plan->callee});
        }
        using Remainder = temp_recomp::UnitRemainderRoutine;
        for (const uint32_t entry : funcs) {
            const auto plan = temp_recomp::RecognizeUnitRemainder(an_, entry);
            if (!plan || indexed_in_body(entry, Remainder::entry_bytes) ||
                indexed_in_body(plan->tail, Remainder::tail_bytes) ||
                indexed_in_body(plan->classifier, Remainder::classifier_bytes) ||
                indexed_in_body(plan->status, Remainder::status_bytes) ||
                indexed_in_body(plan->leaf, Remainder::leaf_bytes)) continue;
            unit_remainders_.emplace(entry, *plan);
            callback_identity_entries_.insert({entry, plan->classifier, plan->status, plan->leaf});
        }
    }
    if (!signed_vertex_quantization_.empty())
        std::fprintf(stderr, "native signed vertex quantization: %zu recognized routines\n",
                     signed_vertex_quantization_.size());
    if (!unit_remainders_.empty())
        std::fprintf(stderr, "native unit remainder: %zu recognized routines\n", unit_remainders_.size());
    packed_vertex_batches_.clear();
    using PackedBatch = temp_recomp::PackedVertexBatchPlan;
    for (const uint32_t entry : funcs) {
        const auto plan = temp_recomp::RecognizePackedVertexBatch(an_, entry);
        if (!plan || !signed_vertex_quantization_.contains(plan->normal) ||
            !unit_remainders_.contains(plan->remainder_entry) ||
            indexed_in_body(plan->begin, plan->resume - plan->begin) ||
            indexed_in_body(plan->vertex, PackedBatch::vertex_bytes) ||
            indexed_in_body(plan->uv, PackedBatch::uv_bytes))
            continue;
        packed_vertex_batches_.emplace(entry, *plan);
        callback_identity_entries_.insert({plan->vertex, plan->uv});
    }
    WriteIfChanged(out_ / "image_native_callbacks.h",temp_recomp::SemaphoreCallbackMetadata(callback_bindings));
    WriteIfChanged(out_ / "image_native_callback_routing.h",temp_recomp::SemaphoreCallbackRoutingMetadata(callback_bindings));
    const auto stack_uniform_sites=temp_recomp::FindUniformStackCalls(an_);
    stack_uniform_direct24_calls_.clear();
    for(size_t i=0;i<stack_uniform_sites.size();++i)if(stack_uniform_sites[i].words==24)
        stack_uniform_direct24_calls_.emplace(stack_uniform_sites[i].call,i);
    WriteIfChanged(out_ / "image_native_stack_uniform.h",
        temp_recomp::UniformStackMetadata(stack_uniform_sites,
            an_.cfg.symbols.contains("TEMP_InlineVertexConstantWriter")?an_.cfg.symbols.at("TEMP_InlineVertexConstantWriter"):0));


    const auto stack_sources=temp_recomp::FindUniformStackSources(an_);
    stack_source_calls_.clear();size_t source_index=0;
    for(const auto&s:stack_sources)stack_source_calls_.emplace(s.call,source_index++);
    WriteIfChanged(out_/"image_native_stack_source.h",temp_recomp::UniformStackSourceMetadata(stack_sources,
        an_.cfg.symbols.contains("TEMP_InlineVertexConstantWriter")?an_.cfg.symbols.at("TEMP_InlineVertexConstantWriter"):0));

    if(an_.cfg.native_primitive_scopes){primitive_regions_=temp_recomp::FindPrimitiveLoopEffects(an_);gather_regions_=temp_recomp::FindGatherPrimitiveEffects(an_);}
    WriteIfChanged(out_/"image_native_gather.h",temp_recomp::GatherPrimitiveMetadata(an_,gather_regions_));
    for(const auto&r:gather_regions_)for(const auto&p:r.effects.paths)for(auto pc:p.helpers)preparation_helpers_.insert(an_.InsnAt(pc)->target);
    WriteIfChanged(out_/"image_native_primitive.h",temp_recomp::PrimitiveLoopMetadata(primitive_regions_));
    if(an_.cfg.native_preparation_scopes)preparation_regions_=temp_recomp::SelectUniformPreparationsForEmission(temp_recomp::FindUniformPreparationEffects(an_));
    std::erase_if(preparation_regions_,[&](const auto&p){return std::any_of(gather_regions_.begin(),gather_regions_.end(),[&](const auto&r){return p.owner==r.entry&&p.effects.begin<r.effects.end&&r.effects.begin<p.effects.end;});});
    for(const auto&p:preparation_regions_){const auto helpers=temp_recomp::PreparationHelperEntries(p.effects);preparation_helpers_.insert(helpers.begin(),helpers.end());}
    WriteIfChanged(out_/"image_native_preparation.h",temp_recomp::UniformPreparationMetadata(preparation_regions_,an_.cfg.symbols.contains("TEMP_InlineVertexConstantWriter")?an_.cfg.symbols.at("TEMP_InlineVertexConstantWriter"):0));
    // shared declarations
    std::string shared = "#pragma once\n#include \"cpu/x86_ops.h\"\n\n";
    shared += "#ifdef TEMP_RECOMP_PROFILE_GUEST_FUNCTIONS\n"
              "#include \"../profiling/guest_function_observation.h\"\n"
              "#endif\n";
    shared += "#ifdef TEMP_RECOMP_PROFILE_REP_MOVSB\n"
              "#include \"../profiling/rep_movsb_observation.h\"\n"
              "#endif\n";
    if (!indexed_source_sites_.empty()) {
        shared += "#include \"indexed_source_call_scope.h\"\n";
        std::set<uint32_t> identities;
        for (const auto& [pc, site] : indexed_source_sites_)
            if (site.access_recipe) identities.insert(site.callee);
        for (auto target : identities)
            shared += F("extern \"C\" bool x86_native_identity_%s();\n", FuncName(target).c_str());
        callback_identity_entries_.insert(identities.begin(), identities.end());
    }
    if(an_.cfg.native_attribute_batches)shared += "#include \"xdk/native_attribute_batch.h\"\n";
    for (uint32_t f : funcs) shared += F("X86_EXTERN_FUNC(%s);\n", FuncName(f).c_str());
    // Missing-library trap bodies are defined only in the mapping TU. Real
    // game code cannot call their synthetic addresses. Keep these private so
    // recognizing another API does not invalidate every lifted partition.
    std::map<std::string, bool> hooks;
    for (auto& [va, h] : an_.cfg.hooks) hooks.emplace(h.call, h.Returns());
    for (auto& [name, returns] : hooks) shared += F("%s %s(X86Context& ctx, uint8_t* base);\n", returns ? "bool" : "void", name.c_str());
    if(!preparation_regions_.empty())shared+="#include \"xdk/native_preparation_scope.h\"\n#include \"image_native_preparation.h\"\n";
    if(!primitive_regions_.empty())shared+="#include \"xdk/native_primitive_scope.h\"\n#include \"image_native_primitive.h\"\n";
    if(!gather_regions_.empty())shared+="#include \"xdk/native_gather_primitive_scope.h\"\n#include \"image_native_gather.h\"\n";
    WriteIfChanged(out_ / "x86_recomp_shared.h", shared);

    const auto include_crt_case_compare = [&](std::string& translation) {
        if (translation.find("temp_recomp::CallGuestCrtCaseCompare<") == std::string::npos) return;
        const auto declarations = F("#ifdef TEMP_RECOMP_NATIVE_CRT_INLINE\n"
                                    "#include \"crt_case_call.h\"\n"
                                    "%sX86_EXTERN_FUNC(__imp__%s);\n"
                                    "#endif\n",
                                    translation.find("temp_recomp::RunLocalCrtLookup<") != std::string::npos ?
                                        "#ifdef TEMP_RECOMP_LINK_NATIVE_CRT_LOCAL_LOOKUP\n"
                                        "#include \"crt_case_lookup.h\"\n"
                                        "#endif\n" : "",
                                    FuncName(crt_case_compare_->entry).c_str());
        // The inline body uses the CPU definitions from the shared header.
        translation.insert(translation.find('\n') + 1, declarations);
    };
    const auto colocated_owners=temp_recomp::GatherPrimitiveColocatedOwners(an_,gather_regions_);
    std::string colocated="#include \"x86_recomp_shared.h\"\n\n";
    std::set<uint32_t>colocated_polling_words,colocated_memory_poll_words;
    // Keep original partition weights and emit each whole owner exactly once.
    // partition by instruction count so the files compile in similar time
    std::set<uint32_t> recognized_byte_writers;
    for (const auto& writer : temp_recomp::FindCrtBufferedWriters(an_))
        recognized_byte_writers.insert(writer.byte_writer);
    std::map<uint32_t, std::set<uint32_t>> buffered_callers;
    size_t total = 0;
    std::vector<size_t> weight(funcs.size());
    for (size_t i = 0; i < funcs.size(); i++) {
        const auto entry = funcs[i];
        const auto body = an_.Body(entry);
        weight[i] = body.size() + 8;
        total += weight[i];
        if (recognized_byte_writers.empty() || colocated_owners.contains(entry)) continue;
        for (const auto address : body) {
            const auto* instruction = an_.InsnAt(address);
            if (instruction && instruction->flow == Flow::Call && instruction->target < entry &&
                recognized_byte_writers.contains(instruction->target))
                buffered_callers[entry].insert(instruction->target);
        }
    }
    uint32_t parts = std::max<uint32_t>(1, an_.cfg.partitions);
    size_t per = total / parts + 1;
    size_t fi = 0;
    size_t crt_inline_pairs = 0;
    for (uint32_t p = 0; p < parts; p++) {
        std::string text = "#include \"x86_recomp_shared.h\"\n\n";
        polling_partition_words_.clear();memory_poll_partition_words_.clear();
        const size_t presentation_before=presentation_setup_count_;
        size_t acc = 0;
        size_t end = fi;
        while (end < funcs.size() && (acc < per || p == parts - 1))
            acc += weight[end++];

        // Direct inlining requires the original definition in this partition.
        // Keep the partition cuts and colocated owner policy unchanged.
        crt_buffered_writers_.clear();
        crt_inline_byte_writers_.clear();
        if (fi < end) {
            for (auto caller = buffered_callers.lower_bound(funcs[fi]);
                 caller != buffered_callers.end() && caller->first <= funcs[end - 1]; ++caller) {
                for (const auto writer : caller->second) {
                    if (colocated_owners.contains(writer) ||
                        !std::binary_search(funcs.begin() + fi, funcs.begin() + end, writer))
                        continue;
                    crt_buffered_writers_[caller->first].insert(writer);
                    crt_inline_byte_writers_.insert(writer);
                    ++crt_inline_pairs;
                }
            }
        }
        while (fi < end) {
            const bool move_owner=colocated_owners.count(funcs[fi])!=0;
            std::set<uint32_t>previous_polling_words,previous_memory_poll_words;
            if(move_owner)previous_memory_poll_words.swap(memory_poll_partition_words_);
            if(move_owner)previous_polling_words.swap(polling_partition_words_);
            auto emitted=EmitFunction(funcs[fi]);
            if(move_owner){
                colocated+=emitted;
                colocated_memory_poll_words.insert(memory_poll_partition_words_.begin(),memory_poll_partition_words_.end());
                memory_poll_partition_words_.insert(previous_memory_poll_words.begin(),previous_memory_poll_words.end());
                colocated_polling_words.insert(polling_partition_words_.begin(),polling_partition_words_.end());
                polling_partition_words_.insert(previous_polling_words.begin(),previous_polling_words.end());
            }else text+=emitted;
            fi++;
        }
        include_crt_case_compare(text);
        if(presentation_setup_count_!=presentation_before)
            text.insert(0,"#include \"xdk/native_presentation_setup.h\"\n");
        if(!polling_partition_words_.empty()){
            std::string declarations="#include \"kernel/polling_delay.h\"\n";
            for(uint32_t word:polling_partition_words_)declarations+=F("inline temp_recomp::PollingWord native_poll_word_%08X;\n",word);
            text.insert(0,declarations);
        }
        if(!memory_poll_partition_words_.empty()){
            std::string declarations="#include \"kernel/memory_poll.h\"\n";
            for(uint32_t word:memory_poll_partition_words_)declarations+=F("inline kernel::MemoryPollWord native_mem_poll_word_%08X;\n",word);
            text.insert(0,declarations);
        }
        if(text.find("d3d::NativeStackSource(ctx,base,")!=std::string::npos)
            text.insert(0,"#include \"xdk/native_stack_uniform_source.h\"\n");
        if(text.find("d3d::NativeStackUniformDirect24(ctx,base,")!=std::string::npos)
            text.insert(0,"#include \"xdk/native_stack_uniform_direct.h\"\n");
        WriteIfChanged(out_ / F("x86_recomp.%u.cpp", p), text);
    }
    crt_buffered_writers_.clear();
    crt_inline_byte_writers_.clear();
    if (crt_inline_pairs)
        std::fprintf(stderr, "native buffered CRT output: %zu colocated caller/writer pairs\n", crt_inline_pairs);

    include_crt_case_compare(colocated);
    if(!colocated_polling_words.empty()){
        std::string declarations="#include \"kernel/polling_delay.h\"\n";
        for(uint32_t word:colocated_polling_words)declarations+=F("inline temp_recomp::PollingWord native_poll_word_%08X;\n",word);
        colocated.insert(0,declarations);
    }
    if(!colocated_memory_poll_words.empty()){
        std::string declarations="#include \"kernel/memory_poll.h\"\n";
        for(uint32_t word:colocated_memory_poll_words)declarations+=F("inline kernel::MemoryPollWord native_mem_poll_word_%08X;\n",word);
        colocated.insert(0,declarations);
    }
    if(colocated.find("d3d::NativePresentationSetup ")!=std::string::npos)
        colocated.insert(0,"#include \"xdk/native_presentation_setup.h\"\n");
    if(colocated.find("d3d::NativeStackSource(ctx,base,")!=std::string::npos)
        colocated.insert(0,"#include \"xdk/native_stack_uniform_source.h\"\n");
    if(colocated.find("d3d::NativeStackUniformDirect24(ctx,base,")!=std::string::npos)
        colocated.insert(0,"#include \"xdk/native_stack_uniform_direct.h\"\n");
    WriteIfChanged(out_/"image_native_gather_owners.inc",colocated);
    std::fprintf(stderr,"native gather colocated owners: %zu;whole definitions,unchanged guest ABI\n",colocated_owners.size());

    std::fprintf(stderr,"native primitives: %zu automatically proven counted loops;runtime opt-in\n",primitive_regions_.size());
    std::fprintf(stderr,"native gather primitives: %zu automatically proven indexed/direct loops;runtime opt-in\n",gather_regions_.size());
    std::fprintf(stderr,"native attribute batches: %zu automatic scopes; runtime opt-in required\n",attribute_batch_count_);
    if(an_.cfg.native_polling_notifications && (!polling_regions_ || polling_regions_->Pairs().empty() || polling_waits_!=polling_regions_->Pairs().size() || polling_publications_!=polling_waits_)){
        std::fprintf(stderr,"native polling notifications: incomplete automatic wait/release pairing\n");return false;
    }
    std::fprintf(stderr,"native polling notifications: %zu paired waits and %zu publications;runtime opt-in\n",polling_waits_,polling_publications_);
    std::fprintf(stderr,"native presentation setup: %zu automatically recognized tails; no packet fallback\n",presentation_setup_count_);
    std::fprintf(stderr,"native device I/O: %zu verified inline polls,%zu cache requests;real GPU completion\n",native_device_polls_,native_cache_requests_);
    std::fprintf(stderr,"native framebuffer: %zu automatically recognized display-start stores\n",native_framebuffer_stores_);
    if(native_hdtv_clocks_)std::fprintf(stderr,"native display clock: %zu inline HDTV clock writes\n",native_hdtv_clocks_);
    std::string map = "#include \"x86_recomp_shared.h\"\n\n";
    uint32_t lo = 0xFFFFFFFF, hi = 0;
    for (auto& s : an_.img.sections) {
        bool code = false;
        for (auto& n : an_.cfg.code_sections) code |= s.name == n;
        for (auto& pfx : an_.cfg.code_prefixes) code |= s.name.rfind(pfx, 0) == 0;
        if (!code) continue;
        lo = std::min(lo, s.va);
        hi = std::max(hi, s.va + s.rsize);
    }
    map += F("const uint32_t X86CodeBase = 0x%Xu;\nconst uint32_t X86CodeEnd = 0x%Xu;\n", lo, hi);
    map += F("const uint32_t X86ImageBase = 0x%Xu;\nconst uint32_t X86ImageEnd = 0x%Xu;\n", an_.img.base,
             an_.img.base + an_.img.image_size);
    map += F("const uint32_t X86EntryPoint = 0x%Xu;\nconst uint32_t X86KernelThunk = 0x%Xu;\n\n", an_.img.entry,
             an_.img.kernel_thunk);
    map += "#if TEMP_RECOMP_SPLIT_FUNCTION_MAP\n#include \"generated_function_map.h\"\n\n";
    map += "namespace {\nconstexpr uint32_t GuestAddresses[] = {\n";
    size_t mapped_count = 0;
    for (uint32_t f : funcs) {
        if (f < lo || f >= hi) continue;
        map += F("\t0x%Xu,\n", f);
        ++mapped_count;
    }
    map += "\t0,\n};\nconstexpr X86Func* HostFunctions[] = {\n";
    for (uint32_t f : funcs)
        if (f >= lo && f < hi) map += F("\t%s,\n", FuncName(f).c_str());
    map += "\tnullptr,\n};\nusing GeneratedMap = temp_recomp::GeneratedFunctionMap<X86Func*>;\n";
    map += "constexpr GeneratedMap::ResumeStack ResumeStacks[] = {\n";
    size_t resume_count = 0;
    for (uint32_t f : funcs) {
        if (f < lo || f >= hi) continue;
        const auto stack = an_.continuation_stacks.find(f);
        if (stack == an_.continuation_stacks.end() || !stack->second) continue;
        map += F("\t{0x%Xu, %d},\n", f, stack->second);
        ++resume_count;
    }
    map += "\t{0, 0},\n};\n}\n\n";
    map += F("extern constinit const GeneratedMap X86GeneratedFunctionMap{\n"
             "\tstd::span(GuestAddresses).first(%zu), std::span(HostFunctions).first(%zu),\n"
             "\tstd::span(ResumeStacks).first(%zu)\n};\n#else\n",
             mapped_count, mapped_count, resume_count);
    map += "const X86FuncMapping X86FuncMappings[] = {\n";
    for (uint32_t f : funcs) {
        auto stack=an_.continuation_stacks.find(f);
        if(stack==an_.continuation_stacks.end())map+=F("\t{0x%Xu, %s},\n",f,FuncName(f).c_str());
        else map+=F("\t{0x%Xu, %s, %d},\n",f,FuncName(f).c_str(),stack->second);
    }
    map += "\t{0, nullptr},\n};\n#endif\n";
    map += "\nconst uint32_t X86Continuations[] = {\n";
    for (uint32_t c : an_.continuations) map += F("\t0x%Xu,\n", c);
    map += "\t0,\n};\n";
    for (uint32_t f : absent) {
        map += F("\nX86_FUNC(__imp__%s) { x86_trap(ctx, 0x%Xu, \"not in this image\"); }\n", FuncName(f).c_str(), f);
        map += F("X86_WEAK_FUNC(%s, __imp__%s)\n", FuncName(f).c_str(), FuncName(f).c_str());
    }
    WriteIfChanged(out_ / "x86_func_mapping.cpp", map);

    std::ostringstream observation_sites;
    observation_sites<<"{\"schema\":1,\"status\":\"diagnostic_only_not_bound\",\"sites\":[";
    bool first_site=true;
    for(auto store:emitted_constant_stores_){const auto&site=constant_header_sites_.at(store);
        if(!first_site)observation_sites<<',';first_site=false;
        observation_sites<<"{\"store\":"<<store<<",\"begin\":"<<site.begin<<",\"end\":"<<site.end<<",\"words\":"<<site.words<<",\"word_shift\":"<<site.word_shift<<'}';
    }
    observation_sites<<"],\"count\":"<<emitted_constant_stores_.size()<<"}\n";
    WriteIfChanged(out_/"image_constant_header_trace.json",observation_sites.str());
    std::string stats = F("functions %zu\ninstructions %zu\nsource_partitions %u\n",
                          funcs.size(), insn_count_, parts);
    stats += "split_function_mapping 1\n";
    for (auto& [k, v] : unimpl_) stats += F("unimplemented %s %zu\n", k.c_str(), v);
    for (const auto& [owner, plan] : packed_vertex_batches_)
        stats += F("packed_vertex_batch %08X %08X %08X %08X %08X %08X\n",
                   owner, plan.begin, plan.call, plan.resume, plan.vertex, plan.uv);
    if (const auto file_slots = temp_recomp::FindResidentFileSlotSites(an_)) {
        const auto& pool = file_slots->pool;
        stats += F("resident_file_pool %08X %08X %08X %08X %08X %u\n",
                   pool.opener, pool.closer, pool.flush, pool.slots, pool.buffers, pool.count);
        for (const auto& open : file_slots->opens)
            stats += F("resident_file_open %08X %08X\n", open.caller, open.call);
        for (const auto& close : file_slots->closes)
            stats += F("resident_file_close %08X %08X %08X %s\n",
                       close.caller, close.start, close.callback, ZydisRegisterGetString(close.receiver));
        if (const auto reader = temp_recomp::FindResidentDecimalPair(an_)) {
            for (const auto vtable : reader->vtables)
                stats += F("resident_file_pair %08X %08X %08X %08X %08X %08X %08X\n",
                           reader->pair, reader->scalar, reader->lexer, reader->decimal,
                           reader->refill, vtable, reader->comment);
        }
    }
    WriteIfChanged(out_ / "x86_recomp_stats.txt", stats);
    std::fprintf(stderr, "%s", stats.c_str());
    return true;
} catch (const temp_recomp::GeneratedOutputError& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return false;
}
