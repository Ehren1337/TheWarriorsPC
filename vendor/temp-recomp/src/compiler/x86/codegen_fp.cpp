// SPDX-License-Identifier: MIT
// From the project's modified XboxXBERecomp recompiler. See LICENSE.

#include <array>
#include <cstdarg>
#include <cstdio>

#include "codegen.h"

static std::string F(const char* f, ...) __attribute__((format(printf, 1, 2)));
static std::string F(const char* f, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

static int StIndex(const ZydisDecodedOperand& o) {
    if (o.type == ZYDIS_OPERAND_TYPE_REGISTER && o.reg.value >= ZYDIS_REGISTER_ST0 && o.reg.value <= ZYDIS_REGISTER_ST7)
        return int(o.reg.value - ZYDIS_REGISTER_ST0);
    return -1;
}

static int XmmIndex(const ZydisDecodedOperand& o) {
    if (o.type == ZYDIS_OPERAND_TYPE_REGISTER && o.reg.value >= ZYDIS_REGISTER_XMM0 && o.reg.value <= ZYDIS_REGISTER_XMM7)
        return int(o.reg.value - ZYDIS_REGISTER_XMM0);
    return -1;
}

static int MmIndex(const ZydisDecodedOperand& o) {
    if (o.type == ZYDIS_OPERAND_TYPE_REGISTER && o.reg.value >= ZYDIS_REGISTER_MM0 && o.reg.value <= ZYDIS_REGISTER_MM7)
        return int(o.reg.value - ZYDIS_REGISTER_MM0);
    return -1;
}

static bool X87Memory32(const ZydisDecodedInstruction& instruction, const ZydisDecodedOperand& operand) {
    return instruction.address_width == 32 && instruction.operand_count_visible == 1 &&
        operand.type == ZYDIS_OPERAND_TYPE_MEMORY && operand.size == 32 &&
        (operand.mem.segment == ZYDIS_REGISTER_DS || operand.mem.segment == ZYDIS_REGISTER_SS);
}

CodeGen::X87FloatCopies CodeGen::PlanX87FloatCopies(uint32_t entry, const std::vector<uint32_t>& body) const {
    X87FloatCopies copies;
    // Mirror the model's eight slots relative to entry TOP. Only copies of
    // unchanged, once-read m32 values qualify. All actual stack effects remain.
    std::array<std::optional<uint32_t>, 8> sources{};
    unsigned top = 0;
    uint32_t next = entry;
    for (uint32_t at : body) {
        const auto* flow = an_.InsnAt(at);
        if (at != next || !flow || (at != entry && an_.functions.contains(at)) ||
            an_.continuations.contains(at) || an_.cfg.hooks.contains(at)) return {};
        ZydisDecodedInstruction in{};
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT]{};
        if (!an_.Decode(at, in, ops) || in.address_width != 32 || (in.attributes & ZYDIS_ATTRIB_IS_PRIVILEGED))
            return {};
        if (flow->flow == Flow::Ret && in.mnemonic == ZYDIS_MNEMONIC_RET && at == body.back()) break;
        if (flow->flow != Flow::Normal || at == body.back()) return {};
        next = at + in.length;

        switch (in.mnemonic) {
        case ZYDIS_MNEMONIC_FLD:
            if (!X87Memory32(in, ops[0])) return {};
            top = (top + 7) & 7;
            sources[top] = at;
            break;
        case ZYDIS_MNEMONIC_FST:
        case ZYDIS_MNEMONIC_FSTP:
            if (!X87Memory32(in, ops[0])) return {};
            if (sources[top]) {
                copies.loads.insert(*sources[top]);
                copies.stores.emplace(at, *sources[top]);
            }
            if (in.mnemonic == ZYDIS_MNEMONIC_FSTP) top = (top + 1) & 7;
            break;
        case ZYDIS_MNEMONIC_MOV:
        case ZYDIS_MNEMONIC_LEA:
        case ZYDIS_MNEMONIC_PUSH:
        case ZYDIS_MNEMONIC_POP:
        case ZYDIS_MNEMONIC_NOP:
            for (unsigned i = 0; i < in.operand_count_visible; ++i) {
                const auto& operand = ops[i];
                if (operand.type == ZYDIS_OPERAND_TYPE_MEMORY &&
                    operand.mem.segment != ZYDIS_REGISTER_DS && operand.mem.segment != ZYDIS_REGISTER_SS) return {};
                if (operand.type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    const auto type = ZydisRegisterGetClass(operand.reg.value);
                    if (type != ZYDIS_REGCLASS_GPR8 && type != ZYDIS_REGCLASS_GPR16 &&
                        type != ZYDIS_REGCLASS_GPR32) return {};
                }
            }
            break;
        default:
            return {};
        }
    }
    // Keep the existing adjacent-pair emitter for small cases.
    if (copies.stores.size() < 2) return {};
    return copies;
}

bool CodeGen::EmitX87FloatCopy(const ZydisDecodedInstruction& load, const ZydisDecodedOperand* source,
                               uint32_t store_va, uint32_t following_va) {
    if (load.mnemonic != ZYDIS_MNEMONIC_FLD || !X87Memory32(load, source[0])) return false;
    ZydisDecodedInstruction store{};
    ZydisDecodedOperand target[ZYDIS_MAX_OPERAND_COUNT]{};
    if (!an_.Decode(store_va, store, target) || store.mnemonic != ZYDIS_MNEMONIC_FSTP ||
        !X87Memory32(store, target[0]) || following_va <= store_va || store_va + store.length != following_va)
        return false;

    // Publish the guest push before the original store, including when that
    // memory access faults. The pop still follows the completed store.
    Line(F("	{ const uint32_t x87_copy = X86_MEM32(%s); x87_push(ctx, x87_load32(x87_copy));",
           AddrExpr(source[0]).c_str()));
    Line("	// " + F("%08X ", store_va) + Text(store_va, store, target));
    Line(F("	  X86_MEM32(%s) = x87_store_loaded32(ctx, x87_copy); X86_BARRIER(); x87_pop(ctx); }",
           AddrExpr(target[0]).c_str()));
    insn_count_ += 2;
    const auto preserves_flags = [](const ZydisDecodedInstruction& instruction) {
        const auto* flags = instruction.cpu_flags;
        return flags && !(flags->modified | flags->set_0 | flags->set_1 | flags->undefined);
    };
    if (!preserves_flags(load) || !preserves_flags(store)) pending_.valid = false;
    return true;
}

bool CodeGen::EmitX87(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops) {
    if (!ZydisMnemonicGetString(in.mnemonic) || ZydisMnemonicGetString(in.mnemonic)[0] != 'f') return false;
    auto m = in.mnemonic;
    int vis = in.operand_count_visible;
    int mi = -1;
    for (int i = 0; i < vis; i++)
        if (ops[i].type == ZYDIS_OPERAND_TYPE_MEMORY) mi = i;
    std::string open = mi >= 0 ? "\t{ uint32_t ea = " + AddrExpr(ops[mi]) + "; " : "\t{ ";
    auto emit = [&](const std::string& s) { Line(open + s + " }"); };
    // value of a floating memory operand
    auto fmem = [&](const ZydisDecodedOperand& o) -> std::string {
        if (o.size == 32) return "x87_load32(X86_MEM32(ea))";
        if (o.size == 64) return "X86_MEMF64(ea)";
        return "x87_load80(X86_PTR(uint8_t, ea))";
    };
    auto imem = [&](const ZydisDecodedOperand& o) -> std::string {
        if (o.size == 16) return "(double)(int16_t)X86_MEM16(ea)";
        if (o.size == 64) return "(double)(int64_t)X86_MEM64(ea)";
        return "(double)(int32_t)X86_MEM32(ea)";
    };
    auto st = [&](int i) { return F("X87_ST(%d)", i); };

    struct Arith {
        ZydisMnemonic m;
        const char* op;
        bool rev, pop, integer;
    };
    static const Arith arith[] = {
        {ZYDIS_MNEMONIC_FADD, "+", false, false, false},   {ZYDIS_MNEMONIC_FADDP, "+", false, true, false},
        {ZYDIS_MNEMONIC_FIADD, "+", false, false, true},   {ZYDIS_MNEMONIC_FSUB, "-", false, false, false},
        {ZYDIS_MNEMONIC_FSUBP, "-", false, true, false},   {ZYDIS_MNEMONIC_FISUB, "-", false, false, true},
        {ZYDIS_MNEMONIC_FSUBR, "-", true, false, false},   {ZYDIS_MNEMONIC_FSUBRP, "-", true, true, false},
        {ZYDIS_MNEMONIC_FISUBR, "-", true, false, true},   {ZYDIS_MNEMONIC_FMUL, "*", false, false, false},
        {ZYDIS_MNEMONIC_FMULP, "*", false, true, false},   {ZYDIS_MNEMONIC_FIMUL, "*", false, false, true},
        {ZYDIS_MNEMONIC_FDIV, "/", false, false, false},   {ZYDIS_MNEMONIC_FDIVP, "/", false, true, false},
        {ZYDIS_MNEMONIC_FIDIV, "/", false, false, true},   {ZYDIS_MNEMONIC_FDIVR, "/", true, false, false},
        {ZYDIS_MNEMONIC_FDIVRP, "/", true, true, false},   {ZYDIS_MNEMONIC_FIDIVR, "/", true, false, true},
    };
    for (auto& a : arith) {
        if (a.m != m) continue;
        std::string dst, src;
        if (mi >= 0) {
            dst = st(0);
            src = a.integer ? imem(ops[mi]) : fmem(ops[mi]);
        } else if (vis >= 2) {
            dst = st(StIndex(ops[0]));
            src = st(StIndex(ops[1]));
        } else {
            dst = st(1);
            src = st(0);
        }
        std::string prefix;
        const bool native_arithmetic=local_x87_||an_.cfg.native_x87_arithmetic;
        const bool captured_m32=native_arithmetic&&mi>=0&&!a.integer&&ops[mi].size==32;
        if(captured_m32){prefix="const uint32_t x87_m32=X86_MEM32(ea); ";src="x87_load32(x87_m32)";}
        std::string expr = a.rev ? "(s " + std::string(a.op) + " d)" : "(d " + std::string(a.op) + " s)";
        if(native_arithmetic){
            const auto operation=std::string(a.op);
            const auto helper=operation=="+"?"ScalarAdd":operation=="-"?"ScalarSubtract":operation=="*"?"ScalarMultiply":"ScalarDivide";
            expr=F("temp_recomp::%s%s(%s,%s%s)",helper,captured_m32?"M32":"",a.rev?"s":"d",a.rev?"d":"s",captured_m32?",x87_m32":"");
        }
        emit(prefix+F("double s = %s; double d = %s; %s = x87_prec(ctx, %s);%s", src.c_str(), dst.c_str(), dst.c_str(), expr.c_str(),
               a.pop ? " x87_pop(ctx);" : ""));
        return true;
    }

    switch (m) {
        case ZYDIS_MNEMONIC_FLD:
            if (x87_float_copies_.loads.contains(va)) {
                Line(F("\tconst uint32_t x87_raw_%08X = X86_MEM32(%s);", va, AddrExpr(ops[mi]).c_str()));
                Line(F("\tx87_push(ctx, x87_load32(x87_raw_%08X));", va));
            } else if (mi >= 0) emit("x87_push(ctx, " + fmem(ops[mi]) + ");");
            else emit(F("double v = %s; x87_push(ctx, v);", st(StIndex(ops[0])).c_str()));
            return true;
        case ZYDIS_MNEMONIC_FILD:
            emit("x87_push(ctx, " + imem(ops[mi]) + ");");
            return true;
        case ZYDIS_MNEMONIC_FST:
        case ZYDIS_MNEMONIC_FSTP: {
            const char* pop = m == ZYDIS_MNEMONIC_FSTP ? " x87_pop(ctx);" : "";
            if (mi >= 0) {
                auto& o = ops[mi];
                if (const auto load = x87_float_copies_.stores.find(va); load != x87_float_copies_.stores.end())
                    emit(F("X86_MEM32(ea) = x87_store_loaded32(ctx, x87_raw_%08X);%s",
                           load->second, m == ZYDIS_MNEMONIC_FSTP ? " X86_BARRIER(); x87_pop(ctx);" : ""));
                else if (o.size == 32) emit(F("X86_MEM32(ea) = x87_store32(ctx, X87_ST(0));%s", pop));
                else if (o.size == 64) emit(F("X86_MEMF64(ea) = X87_ST(0);%s", pop));
                else emit(F("x87_store80(X86_PTR(uint8_t, ea), X87_ST(0));%s", pop));
            } else {
                emit(F("%s = X87_ST(0);%s", st(StIndex(ops[0])).c_str(), pop));
            }
            return true;
        }
        case ZYDIS_MNEMONIC_FIST:
        case ZYDIS_MNEMONIC_FISTP:
        case ZYDIS_MNEMONIC_FISTTP: {
            const char* pop = m != ZYDIS_MNEMONIC_FIST ? " x87_pop(ctx);" : "";
            auto& o = ops[mi];
            std::string v = m == ZYDIS_MNEMONIC_FISTTP ? "std::trunc(X87_ST(0))" : "X87_ST(0)";
            // fcw 0xC00 sets rounding to truncate for the store
            std::string pre = m == ZYDIS_MNEMONIC_FISTTP ? "uint16_t cw = ctx.fcw; ctx.fcw |= 0xC00; " : "";
            std::string post = m == ZYDIS_MNEMONIC_FISTTP ? " ctx.fcw = cw;" : "";
            if (o.size == 16) emit(pre + "X86_MEM16(ea) = (uint16_t)x87_to_i16(ctx, " + v + ");" + post + pop);
            else if (o.size == 64) {
                const char* convert = "x87_to_i64";
                const uint32_t next = va + in.length;
                if (m == ZYDIS_MNEMONIC_FISTP && in.address_width == 32 &&
                    o.mem.segment == ZYDIS_REGISTER_SS && o.mem.index == ZYDIS_REGISTER_NONE &&
                    (o.mem.base == ZYDIS_REGISTER_ESP || o.mem.base == ZYDIS_REGISTER_EBP) &&
                    next > va && body_set_.contains(next) && !labels_.contains(next)) {
                    ZydisDecodedInstruction reload{};
                    ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT]{};
                    if (an_.Decode(next, reload, operands) && reload.mnemonic == ZYDIS_MNEMONIC_FILD &&
                        reload.address_width == 32 && reload.operand_count_visible == 1 &&
                        operands[0].type == ZYDIS_OPERAND_TYPE_MEMORY && operands[0].size == 64) {
                        const auto& source = operands[0].mem;
                        if (source.segment == o.mem.segment && source.base == o.mem.base &&
                            source.index == o.mem.index && source.disp.value == o.mem.disp.value)
                            convert = "x87_to_i64_before_reload";
                    }
                }
                emit(pre + "X86_MEM64(ea) = (uint64_t)" + convert + "(ctx, " + v + ");" + post + pop);
            }
            else emit(pre + "X86_MEM32(ea) = (uint32_t)x87_to_i32(ctx, " + v + ");" + post + pop);
            return true;
        }
        case ZYDIS_MNEMONIC_FXCH: {
            int i = vis ? StIndex(ops[0]) : 1;
            emit(F("double t = X87_ST(0); X87_ST(0) = %s; %s = t;", st(i).c_str(), st(i).c_str()));
            return true;
        }
        case ZYDIS_MNEMONIC_FCOM:
        case ZYDIS_MNEMONIC_FCOMP:
        case ZYDIS_MNEMONIC_FUCOM:
        case ZYDIS_MNEMONIC_FUCOMP:
        case ZYDIS_MNEMONIC_FICOM:
        case ZYDIS_MNEMONIC_FICOMP: {
            bool pop = m == ZYDIS_MNEMONIC_FCOMP || m == ZYDIS_MNEMONIC_FUCOMP || m == ZYDIS_MNEMONIC_FICOMP;
            bool integer = m == ZYDIS_MNEMONIC_FICOM || m == ZYDIS_MNEMONIC_FICOMP;
            // Zydis exposes FUCOMP as ST0,STi,while FCOM/FUCOM can expose
            // only STi. The final visible register is the comparison source.
            std::string src = mi >= 0 ? (integer ? imem(ops[mi]) : fmem(ops[mi])) : vis ? st(StIndex(ops[vis - 1])) : st(1);
            emit(F("x87_compare(ctx, X87_ST(0), %s);%s", src.c_str(), pop ? " x87_pop(ctx);" : ""));
            return true;
        }
        case ZYDIS_MNEMONIC_FCOMPP:
        case ZYDIS_MNEMONIC_FUCOMPP:
            emit("x87_compare(ctx, X87_ST(0), X87_ST(1)); x87_pop(ctx); x87_pop(ctx);");
            return true;
        case ZYDIS_MNEMONIC_FCOMI:
        case ZYDIS_MNEMONIC_FCOMIP:
        case ZYDIS_MNEMONIC_FUCOMI:
        case ZYDIS_MNEMONIC_FUCOMIP: {
            bool pop = m == ZYDIS_MNEMONIC_FCOMIP || m == ZYDIS_MNEMONIC_FUCOMIP;
            emit(F("double a = X87_ST(0), b = %s; bool u = a != a || b != b; zf = u || a == b; pf = u; cf = u || a < b; of = 0; sf = 0;%s",
                   st(StIndex(ops[1])).c_str(), pop ? " x87_pop(ctx);" : ""));
            return true;
        }
        case ZYDIS_MNEMONIC_FTST:
            emit("x87_compare(ctx, X87_ST(0), 0.0);");
            return true;
        case ZYDIS_MNEMONIC_FXAM:
            emit("x87_examine(ctx);");
            return true;
        case ZYDIS_MNEMONIC_FCHS: emit("X87_ST(0) = -X87_ST(0);"); return true;
        case ZYDIS_MNEMONIC_FABS: emit("X87_ST(0) = std::fabs(X87_ST(0));"); return true;
        case ZYDIS_MNEMONIC_FSQRT: emit("X87_ST(0) = x87_prec(ctx, std::sqrt(X87_ST(0)));"); return true;
        // clearing C2 (0x400) reports the argument in range
        case ZYDIS_MNEMONIC_FSIN: emit("X87_ST(0) = std::sin(X87_ST(0)); ctx.fsw &= ~0x400;"); return true;
        case ZYDIS_MNEMONIC_FCOS: emit("X87_ST(0) = std::cos(X87_ST(0)); ctx.fsw &= ~0x400;"); return true;
        case ZYDIS_MNEMONIC_FSINCOS:
            emit("double v = X87_ST(0); X87_ST(0) = std::sin(v); x87_push(ctx, std::cos(v)); ctx.fsw &= ~0x400;");
            return true;
        case ZYDIS_MNEMONIC_FPTAN:
            emit("X87_ST(0) = std::tan(X87_ST(0)); x87_push(ctx, 1.0); ctx.fsw &= ~0x400;");
            return true;
        case ZYDIS_MNEMONIC_FPATAN:
            emit("double v = std::atan2(X87_ST(1), X87_ST(0)); x87_pop(ctx); X87_ST(0) = v;");
            return true;
        case ZYDIS_MNEMONIC_F2XM1: emit("X87_ST(0) = std::exp2(X87_ST(0)) - 1.0;"); return true;
        case ZYDIS_MNEMONIC_FYL2X:
            emit("double v = X87_ST(1) * std::log2(X87_ST(0)); x87_pop(ctx); X87_ST(0) = v;");
            return true;
        case ZYDIS_MNEMONIC_FYL2XP1:
            emit("double v = X87_ST(1) * std::log2(X87_ST(0) + 1.0); x87_pop(ctx); X87_ST(0) = v;");
            return true;
        case ZYDIS_MNEMONIC_FSCALE:
            emit("X87_ST(0) = std::ldexp(X87_ST(0), (int)std::trunc(X87_ST(1)));");
            return true;
        case ZYDIS_MNEMONIC_FRNDINT: emit("X87_ST(0) = x87_round(ctx, X87_ST(0));"); return true;
        case ZYDIS_MNEMONIC_FPREM:
            emit("X87_ST(0) = std::fmod(X87_ST(0), X87_ST(1)); ctx.fsw &= ~0x400;");
            return true;
        case ZYDIS_MNEMONIC_FPREM1:
            emit("X87_ST(0) = std::remainder(X87_ST(0), X87_ST(1)); ctx.fsw &= ~0x400;");
            return true;
        case ZYDIS_MNEMONIC_FXTRACT:
            emit("int e; double v = X87_ST(0); double mnt = std::frexp(v, &e); X87_ST(0) = (double)(e - 1); x87_push(ctx, mnt * 2.0);");
            return true;
        case ZYDIS_MNEMONIC_FLD1: emit("x87_push(ctx, 1.0);"); return true;
        case ZYDIS_MNEMONIC_FLDZ: emit("x87_push(ctx, 0.0);"); return true;
        case ZYDIS_MNEMONIC_FLDPI: emit("x87_push(ctx, 3.14159265358979323846);"); return true;
        case ZYDIS_MNEMONIC_FLDL2E: emit("x87_push(ctx, 1.44269504088896340736);"); return true;
        case ZYDIS_MNEMONIC_FLDL2T: emit("x87_push(ctx, 3.32192809488736234787);"); return true;
        case ZYDIS_MNEMONIC_FLDLN2: emit("x87_push(ctx, 0.693147180559945309417);"); return true;
        case ZYDIS_MNEMONIC_FLDLG2: emit("x87_push(ctx, 0.301029995663981195214);"); return true;
        case ZYDIS_MNEMONIC_FLDCW: emit("ctx.fcw = X86_MEM16(ea);"); return true;
        case ZYDIS_MNEMONIC_FNSTCW: emit("X86_MEM16(ea) = ctx.fcw;"); return true;
        case ZYDIS_MNEMONIC_FNSTSW:
            if (mi >= 0) emit("X86_MEM16(ea) = x87_status(ctx);");
            else emit("ctx.eax = (ctx.eax & 0xFFFF0000u) | x87_status(ctx);");
            return true;
        case ZYDIS_MNEMONIC_FNINIT: emit("ctx.fcw = 0x37F; ctx.fsw = 0; ctx.top = 0;"); return true;  // 0x37F is the power on control word
        case ZYDIS_MNEMONIC_FNCLEX: emit("ctx.fsw &= 0x7F00;"); return true;  // keeps condition codes and TOP
        case ZYDIS_MNEMONIC_FFREE: return true;
        case ZYDIS_MNEMONIC_FINCSTP: emit("ctx.top = (ctx.top + 1) & 7;"); return true;
        case ZYDIS_MNEMONIC_FDECSTP: emit("ctx.top = (ctx.top - 1) & 7;"); return true;
        case ZYDIS_MNEMONIC_FCMOVB: case ZYDIS_MNEMONIC_FCMOVBE: case ZYDIS_MNEMONIC_FCMOVE: case ZYDIS_MNEMONIC_FCMOVNB:
        case ZYDIS_MNEMONIC_FCMOVNBE: case ZYDIS_MNEMONIC_FCMOVNE: case ZYDIS_MNEMONIC_FCMOVNU: case ZYDIS_MNEMONIC_FCMOVU: {
            bool saved = pending_.valid;
            pending_.valid = false;
            std::string c = Cond(m);
            pending_.valid = saved;
            emit(F("if (%s) X87_ST(0) = %s;", c.c_str(), st(StIndex(ops[1])).c_str()));
            return true;
        }
        case ZYDIS_MNEMONIC_FNSTENV:
        case ZYDIS_MNEMONIC_FNSAVE:
            emit("X86_MEM32(ea) = ctx.fcw; X86_MEM32(ea + 4) = x87_status(ctx); X86_MEM32(ea + 8) = 0xFFFF;");
            return true;
        case ZYDIS_MNEMONIC_FLDENV:
        case ZYDIS_MNEMONIC_FRSTOR:
            emit("ctx.fcw = (uint16_t)X86_MEM32(ea); ctx.fsw = (uint16_t)X86_MEM32(ea + 4); ctx.top = (ctx.fsw >> 11) & 7;");
            return true;
        default:
            return false;
    }
}

bool CodeGen::EmitSse(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops) {
    auto m = in.mnemonic;
    int mi = -1;
    for (int i = 0; i < in.operand_count_visible; i++)
        if (ops[i].type == ZYDIS_OPERAND_TYPE_MEMORY) mi = i;
    std::string open = mi >= 0 ? "\t{ uint32_t ea = " + AddrExpr(ops[mi]) + "; " : "\t{ ";
    auto emit = [&](const std::string& s) { Line(open + s + " }"); };
    int d = XmmIndex(ops[0]);
    int s = in.operand_count_visible > 1 ? XmmIndex(ops[1]) : -1;
    // 128 bit source as an X86Xmm expression
    auto src128 = [&]() -> std::string {
        if (s >= 0) return F("ctx.xmm[%d]", s);
        return "*X86_PTR(X86Xmm, ea)";
    };
    auto srcf0 = [&]() -> std::string {
        if (s >= 0) return F("ctx.xmm[%d].f[0]", s);
        return "X86_MEMF32(ea)";
    };
    struct Bin {
        ZydisMnemonic ps, ss;
        const char* expr;
        const char* exact_scalar = nullptr;
        const char* exact_packed = nullptr;
    };
    static const Bin bins[] = {
        {ZYDIS_MNEMONIC_ADDPS, ZYDIS_MNEMONIC_ADDSS, "a + b", "x86_sse_add_scalar", "x86_sse_add_packed"},
        {ZYDIS_MNEMONIC_SUBPS, ZYDIS_MNEMONIC_SUBSS, "a - b", "x86_sse_sub_scalar", "x86_sse_sub_packed"},
        {ZYDIS_MNEMONIC_MULPS, ZYDIS_MNEMONIC_MULSS, "a * b", "x86_sse_mul_scalar", "x86_sse_mul_packed"},
        {ZYDIS_MNEMONIC_DIVPS, ZYDIS_MNEMONIC_DIVSS, "a / b", "x86_sse_div_scalar", "x86_sse_div_packed"},
        {ZYDIS_MNEMONIC_MINPS, ZYDIS_MNEMONIC_MINSS, "sse_min(a, b)"},
        {ZYDIS_MNEMONIC_MAXPS, ZYDIS_MNEMONIC_MAXSS, "sse_max(a, b)"},
        {ZYDIS_MNEMONIC_SQRTPS, ZYDIS_MNEMONIC_SQRTSS, "std::sqrt(b)", "x86_sse_sqrt_scalar", "x86_sse_sqrt_packed"},
        {ZYDIS_MNEMONIC_RCPPS, ZYDIS_MNEMONIC_RCPSS, "1.0f / b"},
        {ZYDIS_MNEMONIC_RSQRTPS, ZYDIS_MNEMONIC_RSQRTSS, "1.0f / std::sqrt(b)", "x86_sse_rsqrt_scalar", "x86_sse_rsqrt_packed"},
    };
    for (auto& b : bins) {
        if (m == b.ps) {
            if (b.exact_packed) {
                emit(F("ctx.xmm[%d] = %s(ctx.xmm[%d], %s);", d, b.exact_packed, d, src128().c_str()));
                return true;
            }
            emit(F("X86Xmm v = %s; for (int i = 0; i < 4; i++) { float a = ctx.xmm[%d].f[i], b = v.f[i]; (void)a; ctx.xmm[%d].f[i] = %s; }",
                   src128().c_str(), d, d, b.expr));
            return true;
        }
        if (m == b.ss) {
            if (b.exact_scalar) {
                const std::string source = srcf0();
                emit(F("ctx.xmm[%d].f[0] = %s(ctx.xmm[%d].f[0], %s);", d, b.exact_scalar, d, source.c_str()));
                return true;
            }
            emit(F("float a = ctx.xmm[%d].f[0], b = %s; (void)a; ctx.xmm[%d].f[0] = %s;", d, srcf0().c_str(), d, b.expr));
            return true;
        }
    }
    switch (m) {
        case ZYDIS_MNEMONIC_MOVAPS:
        case ZYDIS_MNEMONIC_MOVUPS:
        case ZYDIS_MNEMONIC_MOVNTPS:
        case ZYDIS_MNEMONIC_MOVAPD:
        case ZYDIS_MNEMONIC_MOVUPD:
        case ZYDIS_MNEMONIC_MOVDQA:
        case ZYDIS_MNEMONIC_MOVDQU:
            if (d >= 0) emit(F("ctx.xmm[%d] = %s;", d, src128().c_str()));
            else emit(F("*X86_PTR(X86Xmm, ea) = ctx.xmm[%d];", s));
            return true;
        case ZYDIS_MNEMONIC_MOVSS:
            if (d >= 0 && s >= 0) emit(F("ctx.xmm[%d].f[0] = ctx.xmm[%d].f[0];", d, s));
            else if (d >= 0) emit(F("ctx.xmm[%d].u[0] = X86_MEM32(ea); ctx.xmm[%d].u[1] = ctx.xmm[%d].u[2] = ctx.xmm[%d].u[3] = 0;", d, d, d, d));
            else emit(F("X86_MEM32(ea) = ctx.xmm[%d].u[0];", s));
            return true;
        case ZYDIS_MNEMONIC_MOVLPS:
            if (d >= 0) emit(F("ctx.xmm[%d].q[0] = X86_MEM64(ea);", d));
            else emit(F("X86_MEM64(ea) = ctx.xmm[%d].q[0];", s));
            return true;
        case ZYDIS_MNEMONIC_MOVHPS:
            if (d >= 0) emit(F("ctx.xmm[%d].q[1] = X86_MEM64(ea);", d));
            else emit(F("X86_MEM64(ea) = ctx.xmm[%d].q[1];", s));
            return true;
        case ZYDIS_MNEMONIC_MOVLHPS: emit(F("ctx.xmm[%d].q[1] = ctx.xmm[%d].q[0];", d, s)); return true;
        case ZYDIS_MNEMONIC_MOVHLPS: emit(F("ctx.xmm[%d].q[0] = ctx.xmm[%d].q[1];", d, s)); return true;
        case ZYDIS_MNEMONIC_ANDPS:
        case ZYDIS_MNEMONIC_ANDNPS:
        case ZYDIS_MNEMONIC_ORPS:
        case ZYDIS_MNEMONIC_XORPS: {
            const char* e = m == ZYDIS_MNEMONIC_ANDPS ? "a & b" : m == ZYDIS_MNEMONIC_ANDNPS ? "~a & b" : m == ZYDIS_MNEMONIC_ORPS ? "a | b" : "a ^ b";
            emit(F("X86Xmm v = %s; for (int i = 0; i < 4; i++) { uint32_t a = ctx.xmm[%d].u[i], b = v.u[i]; ctx.xmm[%d].u[i] = %s; }",
                   src128().c_str(), d, d, e));
            return true;
        }
        case ZYDIS_MNEMONIC_CMPPS:
            emit(F("ctx.xmm[%d] = x86_sse_cmp_packed<%u>(ctx.xmm[%d], %s);",
                   d, unsigned(ops[2].imm.value.u)&7, d, src128().c_str()));
            return true;
        case ZYDIS_MNEMONIC_CMPSS:
            emit(F("ctx.xmm[%d].u[0] = x86_sse_cmp_scalar<%u>(ctx.xmm[%d].f[0], %s);", d, unsigned(ops[2].imm.value.u)&7, d, srcf0().c_str()));
            return true;
        case ZYDIS_MNEMONIC_COMISS:
        case ZYDIS_MNEMONIC_UCOMISS:
            // C++ comparisons can turn COMISS into UCOMISS, losing its quiet-NaN
            // invalid exception. Keep one original instruction and consume its
            // flags only after it completes; volatile retains MXCSR side effects.
            // Materialize them in this asm. Clang can otherwise leave flag
            // outputs in EFLAGS across intervening guest stack arithmetic,
            // letting a host ADD overwrite the comparison before a branch.
            emit(F("float a = ctx.xmm[%d].f[0], b = %s; uint8_t equal, parity, below; __asm__ volatile(\"%s %%4,%%3; sete %%0; setp %%1; setb %%2\" : \"=q\"(equal), \"=q\"(parity), \"=q\"(below) : \"x\"(a), \"x\"(b) : \"cc\", \"memory\"); zf = equal; pf = parity; cf = below; of = 0; sf = 0;",
                   d, srcf0().c_str(), m == ZYDIS_MNEMONIC_COMISS ? "comiss" : "ucomiss"));
            return true;
        case ZYDIS_MNEMONIC_CVTSI2SS:
            emit(F("ctx.xmm[%d].f[0] = (float)(int32_t)%s;", d, Read(ops[1], "ea").c_str()));
            return true;
        case ZYDIS_MNEMONIC_CVTSS2SI:
            emit(RegWrite(ops[0].reg.value, F("(uint32_t)sse_cvt(%s)", s >= 0 ? F("ctx.xmm[%d].f[0]", s).c_str() : "X86_MEMF32(ea)")));
            return true;
        case ZYDIS_MNEMONIC_CVTTSS2SI:
            emit(RegWrite(ops[0].reg.value, F("(uint32_t)sse_cvtt(%s)", s >= 0 ? F("ctx.xmm[%d].f[0]", s).c_str() : "X86_MEMF32(ea)")));
            return true;
        case ZYDIS_MNEMONIC_CVTPI2PS: {
            std::string src = MmIndex(ops[1]) >= 0 ? F("ctx.mm[%d]", MmIndex(ops[1])) : "X86_MEM64(ea)";
            emit(F("uint64_t v = %s; ctx.xmm[%d].f[0] = (float)(int32_t)(uint32_t)v; ctx.xmm[%d].f[1] = (float)(int32_t)(uint32_t)(v >> 32);",
                   src.c_str(), d, d));
            return true;
        }
        case ZYDIS_MNEMONIC_CVTPS2PI:
        case ZYDIS_MNEMONIC_CVTTPS2PI: {
            std::string src = s >= 0 ? F("ctx.xmm[%d].q[0]", s) : "X86_MEM64(ea)";
            emit(F("ctx.mm[%d] = x86_sse_cvt_pair<%s>(%s);",MmIndex(ops[0]),
                   m == ZYDIS_MNEMONIC_CVTTPS2PI ? "true" : "false",src.c_str()));
            return true;
        }
        case ZYDIS_MNEMONIC_SHUFPS: {
            int imm = int(ops[2].imm.value.u);
            emit(F("X86Xmm a = ctx.xmm[%d], b = %s; ctx.xmm[%d].u[0] = a.u[%d]; ctx.xmm[%d].u[1] = a.u[%d]; ctx.xmm[%d].u[2] = b.u[%d]; ctx.xmm[%d].u[3] = b.u[%d];",
                   d, src128().c_str(), d, imm & 3, d, (imm >> 2) & 3, d, (imm >> 4) & 3, d, (imm >> 6) & 3));
            return true;
        }
        case ZYDIS_MNEMONIC_UNPCKLPS:
            emit(F("X86Xmm a = ctx.xmm[%d], b = %s; ctx.xmm[%d].u[0] = a.u[0]; ctx.xmm[%d].u[1] = b.u[0]; ctx.xmm[%d].u[2] = a.u[1]; ctx.xmm[%d].u[3] = b.u[1];",
                   d, src128().c_str(), d, d, d, d));
            return true;
        case ZYDIS_MNEMONIC_UNPCKHPS:
            emit(F("X86Xmm a = ctx.xmm[%d], b = %s; ctx.xmm[%d].u[0] = a.u[2]; ctx.xmm[%d].u[1] = b.u[2]; ctx.xmm[%d].u[2] = a.u[3]; ctx.xmm[%d].u[3] = b.u[3];",
                   d, src128().c_str(), d, d, d, d));
            return true;
        case ZYDIS_MNEMONIC_MOVMSKPS:
            emit(RegWrite(ops[0].reg.value, F("(ctx.xmm[%d].u[0] >> 31) | (ctx.xmm[%d].u[1] >> 31) << 1 | (ctx.xmm[%d].u[2] >> 31) << 2 | (ctx.xmm[%d].u[3] >> 31) << 3", s, s, s, s)));
            return true;
        case ZYDIS_MNEMONIC_LDMXCSR: emit("ctx.mxcsr = X86_MEM32(ea);"); return true;
        case ZYDIS_MNEMONIC_STMXCSR: emit("X86_MEM32(ea) = ctx.mxcsr;"); return true;
        default:
            return false;
    }
}

bool CodeGen::EmitMmx(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops) {
    auto m = in.mnemonic;
    int mi = -1;
    for (int i = 0; i < in.operand_count_visible; i++)
        if (ops[i].type == ZYDIS_OPERAND_TYPE_MEMORY) mi = i;
    std::string open = mi >= 0 ? "\t{ uint32_t ea = " + AddrExpr(ops[mi]) + "; " : "\t{ ";
    auto emit = [&](const std::string& s) { Line(open + s + " }"); };
    int d = MmIndex(ops[0]);
    int s = in.operand_count_visible > 1 ? MmIndex(ops[1]) : -1;
    if (d < 0 && s < 0 && m != ZYDIS_MNEMONIC_MOVD && m != ZYDIS_MNEMONIC_MOVQ) return false;
    std::string src = s >= 0 ? F("ctx.mm[%d]", s) : mi >= 0 ? "X86_MEM64(ea)" : "0ull";
    if (in.operand_count_visible > 1 && ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) src = F("%lluull", (unsigned long long)ops[1].imm.value.u);
    std::string D = d >= 0 ? F("ctx.mm[%d]", d) : "";

    struct Lane {
        ZydisMnemonic m;
        const char* type;
        const char* expr;
    };
    static const Lane lanes[] = {
        {ZYDIS_MNEMONIC_PADDB, "uint8_t", "a + b"},
        {ZYDIS_MNEMONIC_PADDW, "uint16_t", "a + b"},
        {ZYDIS_MNEMONIC_PADDD, "uint32_t", "a + b"},
        {ZYDIS_MNEMONIC_PADDSB, "int8_t", "sat<int8_t>((int)a + b)"},
        {ZYDIS_MNEMONIC_PADDSW, "int16_t", "sat<int16_t>((int)a + b)"},
        {ZYDIS_MNEMONIC_PADDUSB, "uint8_t", "sat<uint8_t>((int)a + b)"},
        {ZYDIS_MNEMONIC_PADDUSW, "uint16_t", "sat<uint16_t>((int)a + b)"},
        {ZYDIS_MNEMONIC_PSUBB, "uint8_t", "a - b"},
        {ZYDIS_MNEMONIC_PSUBW, "uint16_t", "a - b"},
        {ZYDIS_MNEMONIC_PSUBD, "uint32_t", "a - b"},
        {ZYDIS_MNEMONIC_PSUBSB, "int8_t", "sat<int8_t>((int)a - b)"},
        {ZYDIS_MNEMONIC_PSUBSW, "int16_t", "sat<int16_t>((int)a - b)"},
        {ZYDIS_MNEMONIC_PSUBUSB, "uint8_t", "sat<uint8_t>((int)a - b)"},
        {ZYDIS_MNEMONIC_PSUBUSW, "uint16_t", "sat<uint16_t>((int)a - b)"},
        {ZYDIS_MNEMONIC_PMULLW, "int16_t", "(int16_t)((int)a * b)"},
        {ZYDIS_MNEMONIC_PMULHW, "int16_t", "(int16_t)(((int)a * b) >> 16)"},
        {ZYDIS_MNEMONIC_PMULHUW, "uint16_t", "(uint16_t)(((uint32_t)a * b) >> 16)"},
        {ZYDIS_MNEMONIC_PCMPEQB, "uint8_t", "a == b ? 0xFF : 0"},
        {ZYDIS_MNEMONIC_PCMPEQW, "uint16_t", "a == b ? 0xFFFF : 0"},
        {ZYDIS_MNEMONIC_PCMPEQD, "uint32_t", "a == b ? 0xFFFFFFFFu : 0"},
        {ZYDIS_MNEMONIC_PCMPGTB, "int8_t", "a > b ? -1 : 0"},
        {ZYDIS_MNEMONIC_PCMPGTW, "int16_t", "a > b ? -1 : 0"},
        {ZYDIS_MNEMONIC_PCMPGTD, "int32_t", "a > b ? -1 : 0"},
        {ZYDIS_MNEMONIC_PAVGB, "uint8_t", "(a + b + 1) >> 1"},
        {ZYDIS_MNEMONIC_PAVGW, "uint16_t", "(a + b + 1) >> 1"},
        {ZYDIS_MNEMONIC_PMAXUB, "uint8_t", "a > b ? a : b"},
        {ZYDIS_MNEMONIC_PMINUB, "uint8_t", "a < b ? a : b"},
        {ZYDIS_MNEMONIC_PMAXSW, "int16_t", "a > b ? a : b"},
        {ZYDIS_MNEMONIC_PMINSW, "int16_t", "a < b ? a : b"},
    };
    for (auto& l : lanes)
        if (l.m == m) {
            emit(F("%s = mmx_map2<%s>(%s, %s, [](%s a, %s b) { return %s; });", D.c_str(), l.type, D.c_str(), src.c_str(),
                   l.type, l.type, l.expr));
            return true;
        }
    auto shift = [&](const char* type, const char* op, int bits) {
        bool arith = type[0] == 'i';
        if (arith)
            emit(F("uint64_t n = %s; if (n > %d) n = %d; %s = mmx_map2<%s>(%s, 0, [n](%s a, %s) { return (%s)(a >> n); });",
                   src.c_str(), bits - 1, bits - 1, D.c_str(), type, D.c_str(), type, type, type));
        else
            emit(F("uint64_t n = %s; %s = n >= %d ? 0 : mmx_map2<%s>(%s, 0, [n](%s a, %s) { return (%s)(a %s n); });", src.c_str(),
                   D.c_str(), bits, type, D.c_str(), type, type, type, op));
    };
    switch (m) {
        case ZYDIS_MNEMONIC_MOVQ:
            if (d >= 0) emit(F("%s = %s;", D.c_str(), src.c_str()));
            else emit(F("X86_MEM64(ea) = ctx.mm[%d];", s));
            return true;
        case ZYDIS_MNEMONIC_MOVNTQ:
            emit(F("X86_MEM64(ea) = ctx.mm[%d];", s));
            return true;
        case ZYDIS_MNEMONIC_MOVD:
            if (d >= 0) emit(F("%s = (uint32_t)(%s);", D.c_str(), Read(ops[1], "ea").c_str()));
            else emit(Write(ops[0], "ea", F("(uint32_t)ctx.mm[%d]", s)));
            return true;
        case ZYDIS_MNEMONIC_PAND: emit(F("%s &= %s;", D.c_str(), src.c_str())); return true;
        case ZYDIS_MNEMONIC_PANDN: emit(F("%s = ~%s & %s;", D.c_str(), D.c_str(), src.c_str())); return true;
        case ZYDIS_MNEMONIC_POR: emit(F("%s |= %s;", D.c_str(), src.c_str())); return true;
        case ZYDIS_MNEMONIC_PXOR: emit(F("%s ^= %s;", D.c_str(), src.c_str())); return true;
        case ZYDIS_MNEMONIC_PSLLW: shift("uint16_t", "<<", 16); return true;
        case ZYDIS_MNEMONIC_PSLLD: shift("uint32_t", "<<", 32); return true;
        case ZYDIS_MNEMONIC_PSRLW: shift("uint16_t", ">>", 16); return true;
        case ZYDIS_MNEMONIC_PSRLD: shift("uint32_t", ">>", 32); return true;
        case ZYDIS_MNEMONIC_PSRAW: shift("int16_t", ">>", 16); return true;
        case ZYDIS_MNEMONIC_PSRAD: shift("int32_t", ">>", 32); return true;
        case ZYDIS_MNEMONIC_PSLLQ: emit(F("uint64_t n = %s; %s = n >= 64 ? 0 : %s << n;", src.c_str(), D.c_str(), D.c_str())); return true;
        case ZYDIS_MNEMONIC_PSRLQ: emit(F("uint64_t n = %s; %s = n >= 64 ? 0 : %s >> n;", src.c_str(), D.c_str(), D.c_str())); return true;
        case ZYDIS_MNEMONIC_PMADDWD:
            emit(F("%s = x86_mmx_madd_words(%s, %s);",D.c_str(),D.c_str(),src.c_str()));
            return true;
        case ZYDIS_MNEMONIC_PSADBW:
            emit(F("uint8_t a[8], b[8]; uint64_t x = %s, y = %s; std::memcpy(a, &x, 8); std::memcpy(b, &y, 8); uint32_t s = 0; "
                   "for (int i = 0; i < 8; i++) s += a[i] > b[i] ? a[i] - b[i] : b[i] - a[i]; %s = s;",
                   D.c_str(), src.c_str(), D.c_str()));
            return true;
        case ZYDIS_MNEMONIC_PUNPCKLBW:
        case ZYDIS_MNEMONIC_PUNPCKHBW:
        case ZYDIS_MNEMONIC_PUNPCKLWD:
        case ZYDIS_MNEMONIC_PUNPCKHWD:
        case ZYDIS_MNEMONIC_PUNPCKLDQ:
        case ZYDIS_MNEMONIC_PUNPCKHDQ: {
            int sz = (m == ZYDIS_MNEMONIC_PUNPCKLBW || m == ZYDIS_MNEMONIC_PUNPCKHBW) ? 1
                     : (m == ZYDIS_MNEMONIC_PUNPCKLWD || m == ZYDIS_MNEMONIC_PUNPCKHWD) ? 2 : 4;
            bool hi = m == ZYDIS_MNEMONIC_PUNPCKHBW || m == ZYDIS_MNEMONIC_PUNPCKHWD || m == ZYDIS_MNEMONIC_PUNPCKHDQ;
            emit(F("uint8_t a[8], b[8], r[8]; uint64_t x = %s, y = %s; std::memcpy(a, &x, 8); std::memcpy(b, &y, 8); "
                   "for (int i = 0; i < %d; i++) { std::memcpy(r + i * %d, a + %d + i * %d, %d); std::memcpy(r + i * %d + %d, b + %d + i * %d, %d); } "
                   "std::memcpy(&%s, r, 8);",
                   D.c_str(), src.c_str(), 4 / sz, 2 * sz, hi ? 4 : 0, sz, sz, 2 * sz, sz, hi ? 4 : 0, sz, sz, D.c_str()));
            return true;
        }
        case ZYDIS_MNEMONIC_PACKSSWB:
        case ZYDIS_MNEMONIC_PACKUSWB:
            emit(F("int16_t a[4], b[4]; %s r[8]; uint64_t x = %s, y = %s; std::memcpy(a, &x, 8); std::memcpy(b, &y, 8); "
                   "for (int i = 0; i < 4; i++) { r[i] = sat<%s>(a[i]); r[i + 4] = sat<%s>(b[i]); } std::memcpy(&%s, r, 8);",
                   m == ZYDIS_MNEMONIC_PACKSSWB ? "int8_t" : "uint8_t", D.c_str(), src.c_str(),
                   m == ZYDIS_MNEMONIC_PACKSSWB ? "int8_t" : "uint8_t", m == ZYDIS_MNEMONIC_PACKSSWB ? "int8_t" : "uint8_t", D.c_str()));
            return true;
        case ZYDIS_MNEMONIC_PACKSSDW:
            emit(F("int32_t a[2], b[2]; int16_t r[4]; uint64_t x = %s, y = %s; std::memcpy(a, &x, 8); std::memcpy(b, &y, 8); "
                   "r[0] = sat<int16_t>(a[0]); r[1] = sat<int16_t>(a[1]); r[2] = sat<int16_t>(b[0]); r[3] = sat<int16_t>(b[1]); std::memcpy(&%s, r, 8);",
                   D.c_str(), src.c_str(), D.c_str()));
            return true;
        case ZYDIS_MNEMONIC_PSHUFW: {
            int imm = int(ops[2].imm.value.u);
            emit(F("uint16_t a[4], r[4]; uint64_t x = %s; std::memcpy(a, &x, 8); r[0] = a[%d]; r[1] = a[%d]; r[2] = a[%d]; r[3] = a[%d]; std::memcpy(&%s, r, 8);",
                   src.c_str(), imm & 3, (imm >> 2) & 3, (imm >> 4) & 3, (imm >> 6) & 3, D.c_str()));
            return true;
        }
        case ZYDIS_MNEMONIC_PEXTRW:
            emit(RegWrite(ops[0].reg.value, F("(uint16_t)(ctx.mm[%d] >> (16 * (%d & 3)))", s, int(ops[2].imm.value.u))));
            return true;
        case ZYDIS_MNEMONIC_PINSRW: {
            int sh = 16 * (int(ops[2].imm.value.u) & 3);
            emit(F("%s = (%s & ~(0xFFFFull << %d)) | ((uint64_t)(uint16_t)(%s) << %d);", D.c_str(), D.c_str(), sh,
                   Read(ops[1], "ea").c_str(), sh));
            return true;
        }
        case ZYDIS_MNEMONIC_PMOVMSKB:
            emit(RegWrite(ops[0].reg.value, F("[&] { uint32_t r = 0; for (int i = 0; i < 8; i++) r |= ((ctx.mm[%d] >> (i * 8 + 7)) & 1) << i; return r; }()", s)));
            return true;
        default:
            return false;
    }
}
