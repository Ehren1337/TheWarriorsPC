/*
Scanner from the project's modified XboxXBERecomp integration. The import
baseline is recorded in config/xbox-xbe-source.json. The existing changes
and license terms carry forward.

MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

#include <Zydis/Zydis.h>
#include <toml++/toml.hpp>

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "xbe_file.h"
#include "xbe_image.h"
#include "../analysis/inline_constant_writer.h"
#include "../analysis/inline_constant_headers.h"
#include "../analysis/inline_constant_reserve.h"
#include "../analysis/vertex_attribute_writer.h"
#include "../analysis/device_busy_query.h"
#include "../analysis/resource_data_acquire.h"
#include "../analysis/crt_case_compare.h"
#include "../analysis/xpp_type_lookup.h"

namespace fs = std::filesystem;

namespace {

// Signatures and fingerprints

constexpr uint64_t kMul = 0x100000001B3ull;  // FNV 64 bit prime, the rolling hash base

// operand values taken as image addresses; one range for every title so masks agree
bool IsAddr(uint64_t v) { return v >= 0x10000 && v < 0x4000000; }

// fingerprint constants below kSmall or from kNegative up are frame and counter noise
constexpr uint32_t kSmall = 0x40;
constexpr uint32_t kNegative = 0xFFFFFF00;
// a match by constants needs this many in common, this score, and this lead over every rival
constexpr size_t kMinConstants = 3;
constexpr double kAccept = 0.6;
constexpr double kLead = 0.2;
const char* const kRegs[] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
constexpr int kRegCount = int(std::size(kRegs));

uint64_t Pow(uint32_t n) {
    static std::vector<uint64_t> p{1};
    while (p.size() <= n) p.push_back(p.back() * kMul);
    return p[n];
}

std::string Hex(uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llX", (unsigned long long)v);
    return b;
}

std::string Lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(uint8_t(c)));
    return s;
}

struct Sig {
    uint32_t len = 0;
    uint64_t hash = 0;
    std::vector<Sig> calls;  // callees, two levels deep
    bool leaf = true;        // callees not recorded
    bool deep = false;       // lookalikes exist, always check callees' callees
    std::string sec;         // library section, candidates elsewhere are skipped
    uint32_t count = 1;
    uint32_t nth = 0;
    uint32_t xtlid = 0;      // .XTLID export id, used when the bytes match nothing
    std::vector<uint32_t> k;    // constants, sorted
    std::vector<uint32_t> addresses;  // traced address-range operands left out of k
    std::vector<uint32_t> ret;  // stack bytes each ret pops
    uint8_t regs = 0;           // registers read before written, bit per kRegs
    bool shape = false;         // ret and regs are known
    bool match_constants = true; // false when another API has the same masks
};

std::string Regs(uint8_t m) {
    std::string r;
    for (int i = 0; i < kRegCount; i++)
        if (m >> i & 1) r += (r.empty() ? "" : " ") + std::string(kRegs[i]);
    return r;
}

// share of the constants two functions have in common, repeats counted
double Similar(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    size_t i = 0;
    size_t j = 0;
    size_t both = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] < b[j]) {
            i++;
        } else if (b[j] < a[i]) {
            j++;
        } else {
            both++;
            i++;
            j++;
        }
    }
    return both < kMinConstants ? 0 : double(both) / double(a.size() + b.size() - both);
}

struct DataRef {
    std::string in;
    uint32_t insn = 0;
    bool imm = false;
    uint32_t xtlid = 0;  // .XTLID export id, used when no function has it
    std::vector<std::string> variant_sources; // Explicit reviewed alternate producers.
    bool read_only = false; // Native consumers only read this initialized table.
};

// Sweep and hashing

constexpr uint16_t kMasked = 0x100;  // above every byte value
constexpr size_t kMaxInsnLen = 15;   // longest x86 instruction
constexpr uint32_t kAlign = 16;      // function alignment the linker pads to

// XBE with a masked linear sweep of its code sections
struct Image {
    struct Code {
        std::string name;
        uint32_t va = 0;
        std::vector<uint8_t> b;      // section bytes
        std::vector<uint16_t> m;     // byte, or 0x100 where an address or rel32 target sits
        std::vector<uint8_t> start;  // 1 where the sweep decoded an instruction start
        std::vector<uint64_t> h;     // prefix hashes of m, h[i] covers m[0, i)
    };
    xbe::Image x;
    std::vector<Code> code;
    std::vector<uint32_t> calls;  // rel32 call targets, sorted and unique after Sweep
    std::set<uint32_t> labels;  // targets of conditional and short jumps, inside functions
    ZydisDecoder dec;

    Image() { ZydisDecoderInit(&dec, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32); }

    bool Load(const fs::path& p) {
        std::string err;
        if (xbe::LoadFile(p, x, err)) return true;
        std::fprintf(stderr, "%s: %s\n", p.string().c_str(), err.c_str());
        return false;
    }

    const Code* CodeAt(uint32_t va) const {
        for (auto& c : code)
            if (va >= c.va && va - c.va < c.b.size()) return &c;
        return nullptr;
    }

    bool DecodeAt(const Code& c, size_t o, ZydisDecodedInstruction& in) const {
        ZydisDecoderContext ctx;
        size_t avail = std::min<size_t>(kMaxInsnLen, c.b.size() - o);
        return ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&dec, &ctx, c.b.data() + o, avail, &in));
    }

    bool Decode(uint32_t va, ZydisDecodedInstruction& in) const {
        auto c = CodeAt(va);
        if (!c) return false;
        return DecodeAt(*c, va - c->va, in);
    }

    static uint32_t Target(uint32_t va, const ZydisDecodedInstruction& in) {
        return uint32_t(va + in.length + in.raw.imm[0].value.s);
    }
    static bool Rel32(const ZydisDecodedInstruction& in) {
        return in.raw.imm[0].is_relative && in.raw.imm[0].size == 32;
    }

    // a return, int3 or hlt: the path goes no further
    static bool Stops(const ZydisDecodedInstruction& in) {
        return in.meta.category == ZYDIS_CATEGORY_RET || in.mnemonic == ZYDIS_MNEMONIC_INT3 ||
               in.mnemonic == ZYDIS_MNEMONIC_HLT;
    }

    // decodes one instruction into the sweep, returns its length
    uint32_t SweepInstruction(Code& c, size_t o) {
        ZydisDecodedInstruction in;
        c.start[o] = 1;
        // zero fill between library data and code would swallow the next function's first bytes
        if (!c.b[o] || !DecodeAt(c, o, in)) {
            c.m[o] = c.b[o];
            return 1;
        }
        for (uint32_t i = 0; i < in.length; i++) {
            c.m[o + i] = c.b[o + i];
            if (i) c.start[o + i] = 0;
        }
        MaskAddresses(c, o, in);
        NoteBranch(c, o, in);
        return in.length;
    }

    void MaskAddresses(Code& c, size_t o, const ZydisDecodedInstruction& in) {
        auto mask = [&](uint32_t off) {
            for (uint32_t i = 0; i < 4; i++) c.m[o + off + i] = kMasked;
        };
        if (in.raw.disp.size == 32 && IsAddr(uint32_t(in.raw.disp.value))) mask(in.raw.disp.offset);
        for (auto& im : in.raw.imm)
            if (im.size == 32 && (im.is_relative || IsAddr(uint32_t(im.value.u)))) mask(im.offset);
    }

    // records rel32 call targets and conditional or short jump targets
    void NoteBranch(const Code& c, size_t o, const ZydisDecodedInstruction& in) {
        uint32_t va = c.va + uint32_t(o);
        if (in.meta.category == ZYDIS_CATEGORY_CALL && Rel32(in)) {
            calls.push_back(Target(va, in));
            return;
        }
        bool cond = in.meta.category == ZYDIS_CATEGORY_COND_BR;
        if (in.raw.imm[0].is_relative && (cond || in.raw.imm[0].size == 8)) labels.insert(Target(va, in));
    }

    // sweeps the named sections, then restarts decoding at call targets the sweep ran past
    void Sweep(const std::vector<std::string>& names) {
        for (auto& s : x.sections) {
            if (std::find(names.begin(), names.end(), s.name) == names.end()) continue;
            code.push_back(SweepSection(s));
        }
        FollowCalls();
        std::sort(calls.begin(), calls.end());
        calls.erase(std::unique(calls.begin(), calls.end()), calls.end());
        HashMasks();
    }

    Code SweepSection(const xbe::Section& s) {
        Code c;
        c.name = s.name;
        c.va = s.va;
        uint32_t n = std::min(s.vsize, s.rsize);
        c.b.assign(x.file.begin() + s.raw, x.file.begin() + s.raw + n);
        c.m.resize(n);
        c.start.resize(n);
        for (size_t o = 0; o < n;) o += SweepInstruction(c, o);
        return c;
    }

    void FollowCalls() {
        for (uint32_t va : std::vector<uint32_t>(calls)) {
            auto c = const_cast<Code*>(CodeAt(va));
            if (!c || c->start[va - c->va]) continue;
            size_t o = va - c->va;
            // stops once decoding falls back in step with an instruction start the sweep already has
            do o += SweepInstruction(*c, o);
            while (o < c->b.size() && !c->start[o]);
        }
    }

    // prefix hashes of the masked bytes
    void HashMasks() {
        for (auto& c : code) {
            c.h.resize(c.m.size() + 1);
            // + 1 so zero bytes still change the hash
            for (size_t i = 0; i < c.m.size(); i++) c.h[i + 1] = c.h[i] * kMul + c.m[i] + 1;
        }
    }

    bool IsInstructionStart(uint32_t va) const {
        auto c = CodeAt(va);
        return c && c->start[va - c->va];
    }

    std::optional<uint64_t> Hash(uint32_t va, uint32_t len) const {
        auto c = CodeAt(va);
        if (!c || !len || va - c->va + uint64_t(len) > c->m.size()) return {};
        size_t a = va - c->va;
        return c->h[a + len] - c->h[a] * Pow(len);
    }

    // function extent: reachable code from va, branches followed while below bound
    uint32_t Extent(uint32_t va, uint32_t bound) const {
        std::vector<uint32_t> work{va};
        std::set<uint32_t> seen;
        uint32_t end = va;
        while (!work.empty()) {
            uint32_t p = work.back();
            work.pop_back();
            ZydisDecodedInstruction in;
            while (p >= va && p < bound && seen.insert(p).second && Decode(p, in)) {
                uint32_t q = p + in.length;
                end = std::max(end, q);
                auto cat = in.meta.category;
                if (Stops(in)) break;
                if ((cat == ZYDIS_CATEGORY_UNCOND_BR || cat == ZYDIS_CATEGORY_COND_BR) && in.raw.imm[0].is_relative)
                    work.push_back(Target(p, in));
                if (cat == ZYDIS_CATEGORY_UNCOND_BR) break;
                p = q;
            }
        }
        return end - va;
    }

    template <class F>
    void Walk(uint32_t va, uint32_t len, F f) const {
        ZydisDecodedInstruction in;
        uint32_t i = 0;
        for (uint32_t p = va; p < va + len && Decode(p, in); p += in.length) {
            f(p, i, in);
            i++;
        }
    }

    // rel32 call and jump targets leaving [va, va + len), in order
    std::vector<uint32_t> ExternalTargets(uint32_t va, uint32_t len) const {
        std::vector<uint32_t> r;
        Walk(va, len, [&](uint32_t p, uint32_t, const ZydisDecodedInstruction& in) {
            if (!Rel32(in)) return;
            uint32_t t = Target(p, in);
            if (t < va || t >= va + len) r.push_back(t);
        });
        return r;
    }

    // constants, ret sizes and entry registers of the code reachable inside [va, va + len)
    void Trace(uint32_t va, uint32_t len, Sig& s) const {
        s.shape = true;
        auto c = CodeAt(va);
        std::map<uint32_t, int> seen;  // registers written on every path to an instruction
        std::vector<std::pair<uint32_t, int>> work{{va, 0}};
        while (c && !work.empty()) {
            auto [p, wr] = work.back();
            work.pop_back();
            ZydisDecodedInstruction in;
            ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            while (p >= va && p - va < len) {
                auto it = seen.find(p);
                bool first = it == seen.end();
                // every register written on all earlier paths here is written on this one too: nothing new
                if (!first && !(it->second & ~wr)) break;
                if (!first) wr &= it->second;
                seen[p] = wr;
                size_t o = p - c->va;
                size_t avail = std::min<size_t>(kMaxInsnLen, c->b.size() - o);
                if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&dec, c->b.data() + o, avail, &in, ops))) break;
                auto cat = in.meta.category;
                int rd = 0;
                int wt = 0;
                bool stack = OperandRegisters(in, ops, rd, wt);
                // Alignment identities neither consume nor define a register value.
                // Defining one here would hide a genuine use later in the function.
                if (in.mnemonic == ZYDIS_MNEMONIC_MOV && in.operand_count_visible == 2 &&
                    ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].size == 32 &&
                    ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[1].reg.value == ops[0].reg.value)
                    rd = wt = 0;
                else if (in.mnemonic == ZYDIS_MNEMONIC_LEA && in.operand_count_visible == 2 &&
                    ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].size == 32 &&
                    ops[1].type == ZYDIS_OPERAND_TYPE_MEMORY && in.address_width == 32 &&
                    ops[1].mem.base == ops[0].reg.value && ops[1].mem.index == ZYDIS_REGISTER_NONE &&
                    ops[1].mem.disp.value == 0) rd = wt = 0;
                // clearing a register and saving one on the stack do not read it
                else if (ReadsNothing(in, ops)) rd = 0;
                s.regs |= uint8_t(rd & ~wr);
                wr |= wt;
                if (cat == ZYDIS_CATEGORY_CALL) wr |= 7;  // eax ecx edx
                bool rel = in.raw.imm[0].is_relative;
                if (first && !stack && !rel) AddConstants(*c, in, s);
                if (cat == ZYDIS_CATEGORY_RET) AddRet(in, s);
                if (Stops(in)) break;
                if (cat == ZYDIS_CATEGORY_COND_BR && rel) work.push_back({Target(p, in), wr});
                if (cat == ZYDIS_CATEGORY_UNCOND_BR) {
                    if (!rel) break;
                    p = Target(p, in);
                } else {
                    p += in.length;
                }
            }
        }
        std::sort(s.k.begin(), s.k.end());
        std::sort(s.ret.begin(), s.ret.end());
    }

    // bit per kRegs, 0 for esp and registers outside eax to edi
    static int RegBit(ZydisRegister r) {
        r = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, r);
        bool general = r >= ZYDIS_REGISTER_EAX && r <= ZYDIS_REGISTER_EDI && r != ZYDIS_REGISTER_ESP;
        return general ? 1 << (r - ZYDIS_REGISTER_EAX) : 0;
    }

    // registers the operands read and write; true when the instruction uses the stack
    static bool OperandRegisters(const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops, int& rd, int& wt) {
        // pushed arguments, stack slots and the frame size change with inlining and the callee's convention
        bool stack = ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value == ZYDIS_REGISTER_ESP;
        for (uint32_t i = 0; i < in.operand_count; i++) {
            auto& op = ops[i];
            if (op.type == ZYDIS_OPERAND_TYPE_REGISTER) {
                if (op.actions & ZYDIS_OPERAND_ACTION_MASK_READ) rd |= RegBit(op.reg.value);
                if (op.actions & ZYDIS_OPERAND_ACTION_WRITE) wt |= RegBit(op.reg.value);
            } else if (op.type == ZYDIS_OPERAND_TYPE_MEMORY) {
                rd |= RegBit(op.mem.base) | RegBit(op.mem.index);
                stack |= op.mem.base == ZYDIS_REGISTER_ESP;
            }
        }
        return stack;
    }

    static bool ReadsNothing(const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops) {
        bool same = in.operand_count_visible == 2 && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                    ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value == ops[1].reg.value;
        bool clear = in.mnemonic == ZYDIS_MNEMONIC_XOR || in.mnemonic == ZYDIS_MNEMONIC_SUB ||
                     in.mnemonic == ZYDIS_MNEMONIC_SBB;
        return (same && clear) || (in.mnemonic == ZYDIS_MNEMONIC_PUSH && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER);
    }

    void AddConstants(const Code& c, const ZydisDecodedInstruction& in, Sig& s) const {
        if (in.raw.disp.size) AddConstant(c, uint64_t(in.raw.disp.value), s);
        for (auto& im : in.raw.imm)
            if (im.size) AddConstant(c, im.value.u, s);
    }

    // a library section does not point into .text, so an address there is a constant such as a GPU command
    void AddConstant(const Code& c, uint64_t v64, Sig& s) const {
        uint32_t v = uint32_t(v64);
        auto at = IsAddr(v) ? x.SectionAt(v) : nullptr;
        bool text_in_library = c.name != ".text" && at && at->name == ".text";
        if (v < kSmall || v >= kNegative) return;
        (!IsAddr(v) || text_in_library ? s.k : s.addresses).push_back(v);
    }

    static void AddRet(const ZydisDecodedInstruction& in, Sig& s) {
        uint32_t n = in.raw.imm[0].size ? uint32_t(in.raw.imm[0].value.u) : 0;
        if (std::find(s.ret.begin(), s.ret.end(), n) == s.ret.end()) s.ret.push_back(n);
    }

    // likely function starts: call targets, and code after padding, a return or a jump that is aligned or
    // pointed at and that no conditional or short jump leads to
    std::vector<uint32_t> Starts() const {
        std::vector<uint32_t> r;
        for (uint32_t va : calls)
            if (IsInstructionStart(va)) r.push_back(va);
        for (auto& s : x.sections) {
            uint32_t n = std::min(s.vsize, s.rsize);
            for (uint32_t o = 0; o + 4 <= n; o++) {
                uint32_t v = x.U32(s.raw + o);
                if (StartsAfterEnd(v)) r.push_back(v);
            }
        }
        for (auto& c : code)
            for (uint32_t va = (c.va + kAlign - 1) & ~(kAlign - 1); va - c.va < c.b.size(); va += kAlign)
                if (StartsAfterEnd(va)) r.push_back(va);
        std::sort(r.begin(), r.end());
        r.erase(std::unique(r.begin(), r.end()), r.end());
        return r;
    }

    // a boundary right after a return, jump or padding that no label points at, or a section start
    bool StartsAfterEnd(uint32_t va) const {
        auto c = CodeAt(va);
        if (!c) return false;
        size_t o = va - c->va;
        if (!o) return true;
        if (!c->start[o] || labels.count(va)) return false;
        size_t p = o;
        do p--;
        while (p && !c->start[p]);
        ZydisDecodedInstruction in;
        if (!Decode(c->va + uint32_t(p), in) || p + in.length != o) return false;
        return in.meta.category == ZYDIS_CATEGORY_RET || in.meta.category == ZYDIS_CATEGORY_UNCOND_BR ||
               in.mnemonic == ZYDIS_MNEMONIC_INT3 || in.mnemonic == ZYDIS_MNEMONIC_NOP;
    }

    // deep also checks every level of callees the signature records
    bool CallsMatch(uint32_t va, const Sig& s, bool deep) const {
        auto out = ExternalTargets(va, s.len);
        if (out.size() != s.calls.size()) return false;
        for (size_t i = 0; i < out.size(); i++) {
            auto& c = s.calls[i];
            if (!c.len) continue;
            if (Hash(out[i], c.len) != c.hash) return false;
            if (deep && !c.leaf && !CallsMatch(out[i], c, true)) return false;
        }
        return true;
    }

    // every boundary whose masked bytes and callees match, per signature
    std::vector<std::vector<uint32_t>> Find(const std::vector<const Sig*>& sigs, bool refine = true) const {
        std::map<uint32_t, std::unordered_map<uint64_t, std::vector<size_t>>> by_len;
        for (size_t i = 0; i < sigs.size(); i++)
            if (sigs[i]->len) by_len[sigs[i]->len][sigs[i]->hash].push_back(i);
        std::vector<std::vector<uint32_t>> r(sigs.size());
        for (auto& c : code)
            for (size_t o = 0; o < c.m.size(); o++)
                if (c.start[o]) FindAt(c, o, by_len, sigs, r);
        if (refine) KeepDeepMatches(sigs, r);
        return r;
    }

    void FindAt(const Code& c, size_t o,
                const std::map<uint32_t, std::unordered_map<uint64_t, std::vector<size_t>>>& by_len,
                const std::vector<const Sig*>& sigs, std::vector<std::vector<uint32_t>>& r) const {
        uint32_t va = c.va + uint32_t(o);
        for (auto& [len, idx] : by_len) {
            // by_len is sorted ascending, so every later length runs past the end too
            if (o + len > c.m.size()) break;
            auto it = idx.find(c.h[o + len] - c.h[o] * Pow(len));
            if (it == idx.end()) continue;
            for (size_t i : it->second) {
                bool in_section = sigs[i]->sec.empty() || sigs[i]->sec == c.name;
                if (in_section && CallsMatch(va, *sigs[i], false)) r[i].push_back(va);
            }
        }
    }

    // several hits or known lookalikes: keep the hits whose callees' callees match too
    void KeepDeepMatches(const std::vector<const Sig*>& sigs, std::vector<std::vector<uint32_t>>& r) const {
        for (size_t i = 0; i < sigs.size(); i++) {
            if (r[i].size() <= 1 && !sigs[i]->deep) continue;
            std::vector<uint32_t> deep;
            for (uint32_t va : r[i])
                if (CallsMatch(va, *sigs[i], true)) deep.push_back(va);
            // when no hit passes, the shallow hits stay unless the signature is deep
            if (!deep.empty() || sigs[i]->deep) r[i] = deep;
        }
    }

    std::optional<uint32_t> Operand(uint32_t va, uint32_t len, const DataRef& d) const {
        std::optional<uint32_t> r;
        Walk(va, len, [&](uint32_t, uint32_t i, const ZydisDecodedInstruction& in) {
            if (i != d.insn) return;
            if (d.imm) {
                for (auto& im : in.raw.imm)
                    if (im.size == 32 && !im.is_relative) r = uint32_t(im.value.u);
            } else if (in.raw.disp.size == 32) {
                r = uint32_t(in.raw.disp.value);
            }
        });
        return r;
    }

    // .XTLID: export id and address pairs
    std::vector<std::pair<uint32_t, uint32_t>> Exports() const {
        constexpr uint32_t kEntryBytes = 8;    // id then address
        constexpr uint32_t kAddressOffset = 4;
        std::vector<std::pair<uint32_t, uint32_t>> r;
        for (auto& s : x.sections)
            for (uint32_t o = 0; s.name == ".XTLID" && o + kEntryBytes <= std::min(s.vsize, s.rsize); o += kEntryBytes)
                r.push_back({x.U32(s.raw + o), x.U32(s.raw + o + kAddressOffset)});
        return r;
    }
};

// Signature file

struct SigFile {
    std::map<std::string, Sig> symbols;
    std::map<std::string, Sig> anchors;
    std::map<std::string, DataRef> data;
    std::set<std::string> names;  // every [symbols] name, with or without a signature
};

// callee: [len, hash] or [len, hash, [callees]]
void ReadCalls(const toml::array& a, Sig& s) {
    for (auto& e : a) {
        auto c = e.as_array();
        if (!c || c->size() < 2) continue;
        Sig k;
        k.len = uint32_t(c->get(0)->value_or(int64_t(0)));
        k.hash = std::stoull(c->get(1)->value_or(std::string("0")), nullptr, 0);
        if (c->size() > 2 && c->get(2)->as_array()) {
            k.leaf = false;
            ReadCalls(*c->get(2)->as_array(), k);
        }
        s.calls.push_back(k);
    }
}

Sig ReadSig(const toml::table& t) {
    Sig s;
    s.len = uint32_t(t["len"].value_or(int64_t(0)));
    s.hash = std::stoull(t["hash"].value_or(std::string("0")), nullptr, 0);
    s.count = uint32_t(t["count"].value_or(int64_t(1)));
    s.nth = uint32_t(t["nth"].value_or(int64_t(0)));
    s.leaf = false;
    s.deep = t["deep"].value_or(false);
    s.match_constants = t["match_constants"].value_or(true);
    s.sec = t["sec"].value_or(std::string());
    s.xtlid = uint32_t(t["xtlid"].value_or(int64_t(0)));
    if (auto a = t["calls"].as_array()) ReadCalls(*a, s);
    if (auto a = t["k"].as_array())
        for (auto& e : *a) s.k.push_back(uint32_t(e.value_or(int64_t(0))));
    if (auto a = t["ret"].as_array())
        for (auto& e : *a) s.ret.push_back(uint32_t(e.value_or(int64_t(0))));
    else if (auto v = t["ret"].value<int64_t>())
        s.ret.push_back(uint32_t(*v));
    if (auto a = t["regs"].as_array()) {
        s.shape = true;
        for (auto& e : *a)
            for (int i = 0; i < kRegCount; i++)
                if (e.value_or(std::string()) == kRegs[i]) s.regs |= uint8_t(1 << i);
    }
    return s;
}

std::string WriteCalls(const Sig& s) {
    std::string r = "[";
    for (size_t i = 0; i < s.calls.size(); i++) {
        auto& c = s.calls[i];
        r += (i ? ", [" : "[") + Hex(c.len) + ", \"" + Hex(c.hash) + "\"";
        if (!c.leaf) r += ", " + WriteCalls(c);
        r += "]";
    }
    return r + "]";
}

std::string WriteSig(const Sig& s) {
    if (!s.len) return s.xtlid ? "{xtlid = " + Hex(s.xtlid) + "}" : "{}";
    std::string r = "{sec = \"" + s.sec + "\", len = " + Hex(s.len) + ", hash = \"" + Hex(s.hash) + "\"";
    if (s.xtlid) r += ", xtlid = " + Hex(s.xtlid);
    if (s.count > 1) r += ", count = " + std::to_string(s.count) + ", nth = " + std::to_string(s.nth);
    if (s.deep) r += ", deep = true";
    if (!s.match_constants) r += ", match_constants = false";
    if (!s.calls.empty()) r += ", calls = " + WriteCalls(s);
    auto list = [&](const char* key, const std::vector<uint32_t>& v, bool hex) {
        if (v.empty()) return;
        r += std::string(", ") + key + " = " + (hex || v.size() > 1 ? "[" : "");
        for (size_t i = 0; i < v.size(); i++) r += (i ? ", " : "") + (hex ? Hex(v[i]) : std::to_string(v[i]));
        r += hex || v.size() > 1 ? "]" : "";
    };
    list("k", s.k, true);
    list("ret", s.ret, false);
    if (s.shape) {
        r += ", regs = [";
        int n = 0;
        for (int i = 0; i < kRegCount; i++)
            if (s.regs >> i & 1) r += std::string(n++ ? ", \"" : "\"") + kRegs[i] + "\"";
        r += "]";
    }
    return r + "}";
}

// the parsed file, or nothing after printing why it does not parse
std::optional<toml::table> ParseToml(const fs::path& p) {
    try {
        return toml::parse_file(p.string());
    } catch (const toml::parse_error& e) {
        std::fprintf(stderr, "%s: %s\n", p.string().c_str(), std::string(e.description()).c_str());
        return std::nullopt;
    }
}

bool LoadSigs(const fs::path& p, SigFile& f) {
    std::optional<toml::table> parsed = ParseToml(p);
    if (!parsed) return false;
    toml::table& t = *parsed;
    for (auto [key, out] : {std::pair{"symbols", &f.symbols}, std::pair{"anchors", &f.anchors}})
        if (auto s = t[key].as_table())
            for (auto& [k, v] : *s) {
                (*out)[std::string(k.str())] = v.as_table() ? ReadSig(*v.as_table()) : Sig{};
                if (out == &f.symbols) f.names.insert(std::string(k.str()));
            }
    if (auto s = t["data"].as_table())
        for (auto& [k, v] : *s) {
            DataRef d;
            if (auto e = v.as_table()) {
                d.in = (*e)["in"].value_or(std::string());
                d.insn = uint32_t((*e)["insn"].value_or(int64_t(0)));
                d.imm = (*e)["op"].value_or(std::string()) == "imm";
                d.xtlid = uint32_t((*e)["xtlid"].value_or(int64_t(0)));
                const auto access = (*e)["access"].value_or(std::string("write"));
                if (access != "write" && access != "read") {
                    std::fprintf(stderr, "%s: invalid data access %s\n", p.string().c_str(), std::string(k.str()).c_str());
                    return false;
                }
                d.read_only = access == "read";
                if (auto sources = (*e)["variant_sources"].as_array())
                    for (auto& source : *sources) {
                        auto name = source.value<std::string>();
                        if (!name || (!f.symbols.count(*name) && !f.anchors.count(*name))) {
                            std::fprintf(stderr, "%s: invalid reviewed data source %s\n", p.string().c_str(), std::string(k.str()).c_str());
                            return false;
                        }
                        d.variant_sources.push_back(*name);
                    }
            }
            f.data[std::string(k.str())] = d;
        }
    return true;
}

// Sign mode

// recompiler config, read when signing
struct Config {
    fs::path root;
    std::string xbe;
    std::vector<std::string> code_sections;
    std::map<std::string, uint32_t> symbols;
    std::map<std::string, uint32_t> data;
    std::map<std::string, uint32_t> xtlid;  // export ids of functions no signing title links
    std::map<uint32_t, std::string> functions;
};

bool LoadConfig(const fs::path& p, Config& cfg) {
    std::optional<toml::table> parsed = ParseToml(p);
    if (!parsed) return false;
    toml::table& t = *parsed;
    if (auto a = t["includes"].as_array())
        for (auto& i : *a)
            if (auto s = i.value<std::string>(); s && !LoadConfig(p.parent_path() / *s, cfg)) return false;
    if (auto v = t["xbe"]["path"].value<std::string>()) cfg.xbe = *v;
    if (auto a = t["xbe"]["code_sections"].as_array())
        for (auto& i : *a) cfg.code_sections.push_back(i.value_or(std::string()));
    for (auto [key, out] :
         {std::pair{"symbols", &cfg.symbols}, std::pair{"data", &cfg.data}, std::pair{"xtlid", &cfg.xtlid}})
        if (auto s = t[key].as_table())
            for (auto& [k, v] : *s) (*out)[std::string(k.str())] = uint32_t(v.value_or(int64_t(0)));
    if (auto s = t["functions"].as_table())
        for (auto& [k, v] : *s)
            cfg.functions[uint32_t(std::stoul(std::string(k.str()), nullptr, 0))] = v.value_or(std::string());
    return true;
}

std::string Plain(std::string n) {
    if (auto i = n.find("::"); i != std::string::npos) n = n.substr(i + 2);
    return n;
}

// function length from va, up to the next known start or the end of its section
uint32_t ExtentBefore(const Image& img, const Image::Code& c, uint32_t va, const std::vector<uint32_t>& starts) {
    auto next = std::upper_bound(starts.begin(), starts.end(), va);
    uint32_t bound = next == starts.end() ? ~0u : *next;
    return img.Extent(va, uint32_t(std::min<uint64_t>(bound, c.va + c.b.size())));
}

// one signing title: its config, swept image and sorted known function starts
struct Title {
    fs::path cp;
    Config cfg;
    Image img;
    std::vector<uint32_t> known;
};

constexpr int kCallDepth = 2;  // callee levels a signature records

Sig SweepSig(const Image& img, const std::vector<uint32_t>& known, uint32_t va, int depth) {
    Sig s;
    auto c = img.CodeAt(va);
    if (!c || !img.IsInstructionStart(va)) return s;
    s.len = ExtentBefore(img, *c, va, known);
    s.hash = img.Hash(va, s.len).value_or(0);
    s.leaf = depth == kCallDepth;
    if (!s.leaf)
        for (uint32_t t : img.ExternalTargets(va, s.len)) s.calls.push_back(SweepSig(img, known, t, depth + 1));
    return s;
}

Sig MakeSig(const Title& t, uint32_t va) {
    if (!t.img.IsInstructionStart(va))
        std::fprintf(stderr, "%s: %s is not on the linear sweep\n", t.cp.filename().string().c_str(), Hex(va).c_str());
    Sig s = SweepSig(t.img, t.known, va, 0);
    if (s.len) s.sec = t.img.CodeAt(va)->name;
    return s;
}

// identical functions keep their place in link order
void RankSigs(const Title& t, std::map<std::string, Sig>& sigs, const std::map<std::string, uint32_t>& at) {
    const Image& img = t.img;
    std::vector<const Sig*> v;
    std::vector<std::string> n;
    for (auto& [name, s] : sigs) {
        if (!at.count(name) || !s.len) continue;
        v.push_back(&s);
        n.push_back(name);
    }
    auto hits = img.Find(v, false);
    for (size_t i = 0; i < v.size(); i++) {
        auto& s = sigs[n[i]];
        s.deep = hits[i].size() > 1;
        if (s.deep)
            std::erase_if(hits[i], [&](uint32_t va) { return !img.CallsMatch(va, s, true); });
        auto it = std::find(hits[i].begin(), hits[i].end(), at.at(n[i]));
        if (it == hits[i].end()) {
            std::fprintf(stderr, "%s: %s does not match itself\n", t.cp.filename().string().c_str(), n[i].c_str());
            s = {};
            continue;
        }
        s.count = uint32_t(hits[i].size());
        s.nth = uint32_t(it - hits[i].begin());
    }
}

// signs the title's named functions no earlier title signed; returns their addresses
std::map<std::string, uint32_t> SignSymbols(const Title& t, const std::set<std::string>& skip, SigFile& sf,
                                            std::map<std::string, std::string>& origin) {
    std::map<std::string, uint32_t> fresh;
    for (auto& [n, id] : t.cfg.xtlid) {
        if (skip.count(n)) continue;
        sf.names.insert(n);
        sf.symbols[n].xtlid = id;
    }
    for (auto& [n, va] : t.cfg.symbols) {
        if (skip.count(n)) continue;
        sf.names.insert(n);
        for (auto& [id, eva] : t.img.Exports())
            if (id && va && eva == va && !sf.symbols[n].xtlid) sf.symbols[n].xtlid = id;
        if (!va || sf.symbols[n].len) continue;
        // MakeSig returns a fresh signature: carry the export id found above over to it
        uint32_t id = sf.symbols[n].xtlid;
        sf.symbols[n] = MakeSig(t, va);
        sf.symbols[n].xtlid = id;
        if (sf.symbols[n].len) t.img.Trace(va, sf.symbols[n].len, sf.symbols[n]);
        fresh[n] = va;
        origin[n] = t.cp.filename().string();
    }
    return fresh;
}

// data: the first unique signed function using the address, then a named library function, then any
// function called outside .text (game code there would not carry over)
std::vector<std::pair<std::string, uint32_t>> DataCandidates(const Title& t,
                                                             const std::map<std::string, uint32_t>& fresh,
                                                             const SigFile& sf, const std::string& dn) {
    std::vector<std::pair<std::string, uint32_t>> order;
    for (auto& [n, va] : fresh)
        if (sf.symbols.at(n).count == 1) order.push_back({n, va});
    for (auto& [va, n] : t.cfg.functions) order.push_back({Plain(n), va});
    for (uint32_t va : t.img.calls)
        if (t.img.CodeAt(va) && t.img.CodeAt(va)->name != ".text") order.push_back({dn + "_ref", va});
    return order;
}

// the first instruction of function n in [va, va + len) with dva as displacement or immediate
std::optional<DataRef> FindRef(const Image& img, const std::string& n, uint32_t va, uint32_t len, uint32_t dva) {
    std::optional<DataRef> ref;
    img.Walk(va, len, [&](uint32_t, uint32_t i, const ZydisDecodedInstruction& in) {
        if (ref) return;
        if (in.raw.disp.size == 32 && uint32_t(in.raw.disp.value) == dva) ref = DataRef{n, i, false};
        for (auto& im : in.raw.imm)
            if (!ref && im.size == 32 && !im.is_relative && uint32_t(im.value.u) == dva)
                ref = DataRef{n, i, true};
    });
    return ref;
}

// signs n at va as an anchor; false and dropped when identical functions exist
bool AddAnchor(const Title& t, SigFile& sf, std::map<std::string, uint32_t>& anchor_at, const std::string& n,
               uint32_t va) {
    sf.anchors[n] = MakeSig(t, va);
    anchor_at[n] = va;
    RankSigs(t, sf.anchors, anchor_at);
    if (sf.anchors[n].count == 1) return true;
    sf.anchors.erase(n);
    return false;
}

// points each config data address at an instruction of a signed function or anchor, or at its .XTLID id
void SignData(const Title& t, const std::set<std::string>& skip, const std::map<std::string, uint32_t>& fresh,
              SigFile& sf) {
    std::map<std::string, uint32_t> anchor_at;
    for (auto& [dn, dva] : t.cfg.data) {
        if (skip.count(dn) || !sf.data[dn].in.empty() || sf.data[dn].xtlid || !dva) continue;
        std::vector<std::pair<std::string, uint32_t>> order = DataCandidates(t, fresh, sf, dn);
        for (auto& [n, va] : order) {
            bool is_sym = fresh.count(n) && fresh.at(n) == va;
            if (!is_sym && sf.names.count(n)) continue;
            uint32_t len = is_sym ? sf.symbols[n].len : MakeSig(t, va).len;
            std::optional<DataRef> ref = FindRef(t.img, n, va, len, dva);
            if (!ref) continue;
            if (!is_sym && sf.anchors.count(n)) continue;
            if (!is_sym && !AddAnchor(t, sf, anchor_at, n, va)) continue;
            sf.data[dn] = *ref;
            break;
        }
        for (auto& [id, va] : t.img.Exports())
            if (va == dva) sf.data[dn].xtlid = id;
        if (sf.data[dn].in.empty() && !sf.data[dn].xtlid)
            std::fprintf(stderr, "%s: no function uses %s\n", t.cp.filename().string().c_str(), dn.c_str());
    }
}

// signs one title's functions and data; false when its config or image does not load
bool SignTitle(const fs::path& cp, const std::set<std::string>& skip, SigFile& sf,
               std::map<std::string, std::string>& origin) {
    Title t;
    t.cp = cp;
    Config& cfg = t.cfg;
    if (!LoadConfig(cp, cfg)) return false;
    cfg.root = cp.parent_path().parent_path();
    Image& img = t.img;
    if (!img.Load(cfg.root / cfg.xbe)) return false;
    std::vector<uint32_t>& known = t.known;
    for (auto& [n, va] : cfg.symbols)
        if (va) known.push_back(va);
    for (auto& [va, n] : cfg.functions) known.push_back(va);
    img.Sweep(cfg.code_sections);
    known.insert(known.end(), img.calls.begin(), img.calls.end());
    std::sort(known.begin(), known.end());
    std::map<std::string, uint32_t> fresh = SignSymbols(t, skip, sf, origin);
    RankSigs(t, sf.symbols, fresh);
    SignData(t, skip, fresh, sf);
    return true;
}

std::string WriteData(const DataRef& d) {
    std::string e;
    if (!d.in.empty()) {
        const char* op = d.imm ? "imm" : "disp";
        e = std::string("in = \"") + d.in + "\", insn = " + std::to_string(d.insn) + ", op = \"" + op + "\"";
    }
    if (d.xtlid) e += (e.empty() ? "" : ", ") + std::string("xtlid = ") + Hex(d.xtlid);
    if (d.read_only) e += (e.empty() ? "" : ", ") + std::string("access = \"read\"");
    if (!d.variant_sources.empty()) {
        e += (e.empty() ? "" : ", ") + std::string("variant_sources = [");
        for (size_t i = 0; i < d.variant_sources.size(); ++i)
            e += (i ? ", \"" : "\"") + d.variant_sources[i] + "\"";
        e += "]";
    }
    return "{" + e + "}";
}

std::string SigFileText(SigFile& sf) {
    std::string s =
        "# XDK library signatures read by xbe_symbols, written by xbe_symbols in sign mode. No library bytes stored.\n"
        "# [symbols] name = {sec, len, hash, calls, deep, count, nth}: hash of len bytes from the function start in\n"
        "# section sec, image addresses and rel32 targets masked; calls = [len, hash, calls] of each rel32 call or\n"
        "# jump target outside it, in order, two levels deep; deep = lookalikes exist, so the callees' callees must\n"
        "# match too; count and nth pick one of identical functions by link order; xtlid = its .XTLID export id,\n"
        "# used when the bytes match nothing. {} = no signature, stays 0.\n"
        "# k = its constants, sorted: immediates and displacements of instructions that do not use the stack, when\n"
        "# not an image address, a branch target or below 0x40; an address inside .text counts in a library section,\n"
        "# which holds no such pointer. ret = stack bytes its rets pop, regs = registers it reads before it writes\n"
        "# them. Missing bytes may match k unless match_constants = false; ret and regs show a changed convention.\n"
        "# [anchors] functions only used to find data. [data] in = function, insn = instruction index, op = operand,\n"
        "# xtlid = the id .XTLID lists the address under, used when in finds nothing.\n";
    s += "\n[symbols]\n";
    for (auto& n : sf.names) s += n + " = " + WriteSig(sf.symbols[n]) + "\n";
    s += "\n[anchors]\n";
    for (auto& [n, sig] : sf.anchors) s += n + " = " + WriteSig(sig) + "\n";
    s += "\n[data]\n";
    for (auto& [n, d] : sf.data) s += n + " = " + WriteData(d) + "\n";
    return s;
}

void PrintSigned(const fs::path& out, const std::vector<fs::path>& configs, SigFile& sf,
                 const std::map<std::string, std::string>& origin) {
    size_t signed_count = 0;
    for (auto& n : sf.names) signed_count += sf.symbols[n].len != 0;
    std::fprintf(stderr, "%s: %zu of %zu functions signed, %zu anchors, %zu data\n", out.string().c_str(),
                 signed_count, sf.names.size(), sf.anchors.size(), sf.data.size());
    for (auto& [n, o] : origin)
        if (o != configs[0].filename().string() && sf.symbols[n].len)
            std::fprintf(stderr, "  %s from %s\n", n.c_str(), o.c_str());
}

// signatures of every named function of the given titles; the first title that has a name wins
int Sign(const fs::path& out, const std::vector<fs::path>& configs, const std::set<std::string>& skip) {
    SigFile sf;
    std::map<std::string, std::string> origin;
    for (auto& cp : configs)
        if (!SignTitle(cp, skip, sf, origin)) return 1;
    std::ofstream(out, std::ios::binary) << SigFileText(sf);
    PrintSigned(out, configs, sf, origin);
    return 0;
}

// Scan mode

std::vector<std::string> GuessCode(const xbe::Image& x) {
    static const std::set<std::string> data = {".rdata", ".data", ".data1", ".XTLID", "DOLBY", "XON_RD", "dsstdfx"};
    std::vector<std::string> r;
    for (auto& s : x.sections) {
        const auto& n = s.name;
        if (!(s.flags & xbe::kExecutable) || data.count(n) || n.rfind("$$", 0) == 0 ||
            (n.size() > 4 && n.compare(n.size() - 4, 4, "DATA") == 0))
            continue;
        if (std::find(r.begin(), r.end(), n) == r.end()) r.push_back(n);
    }
    return r;
}

std::string Table(const std::map<std::string, uint32_t>& m) {
    std::vector<std::string> keys;
    size_t w = 0;
    for (auto& [k, v] : m) {
        keys.push_back(k);
        w = std::max(w, k.size());
    }
    std::sort(keys.begin(), keys.end(), [](auto& a, auto& b) { return Lower(a) < Lower(b); });
    std::string s;
    for (auto& k : keys) {
        char b[16];
        std::snprintf(b, sizeof b, m.at(k) ? "0x%06X" : "0", m.at(k));
        s += k + std::string(w - k.size() + 1, ' ') + "= " + b + "\n";
    }
    return s;
}

void PrintLibraries(const fs::path& xbe_path, const xbe::Image& x) {
    std::fprintf(stderr, "%s: title %08X\n  libraries:", xbe_path.filename().string().c_str(), x.title_id);
    for (auto& l : x.libraries) std::fprintf(stderr, " %s %u.%u.%u", l.name.c_str(), l.major, l.minor, l.build);
    std::fprintf(stderr, "\n");
}

// the D3D8 or XAPILIB build picks the signature set first, then any library's build
std::vector<uint16_t> WantedBuilds(const xbe::Image& x) {
    std::vector<uint16_t> want;
    for (const char* pick : {"D3D8", "D3D8LTCG", "XAPILIB"})
        for (auto& l : x.libraries)
            if (l.name == pick) want.push_back(l.build);
    for (auto& l : x.libraries) want.push_back(l.build);
    return want;
}

// the signature folder for the image's library builds, empty after listing the available ones
fs::path SignatureDir(const xbe::Image& x, const fs::path& xdk, uint16_t& build) {
    for (auto b : WantedBuilds(x)) {
        if (!fs::exists(xdk / std::to_string(b) / "signatures.toml")) continue;
        build = b;
        return xdk / std::to_string(b);
    }
    std::fprintf(stderr, "no signatures for these library builds; available:");
    std::error_code ec;
    for (auto& e : fs::directory_iterator(xdk, ec))
        if (fs::exists(e.path() / "signatures.toml"))
            std::fprintf(stderr, " %s", e.path().filename().string().c_str());
    std::fprintf(stderr, "\n");
    return {};
}

// unique hits, and the nth of identical functions; several hits for one name are reported
void ResolveHits(const std::vector<const Sig*>& v, const std::vector<std::string>& n,
                 const std::vector<std::vector<uint32_t>>& hits, std::map<std::string, uint32_t>& found,
                 std::vector<std::string>& report) {
    for (size_t i = 0; i < v.size(); i++)
        if (hits[i].size() == 1 && v[i]->count == 1) found[n[i]] = hits[i][0];
    for (size_t i = 0; i < v.size(); i++) {
        auto& h = hits[i];
        auto& s = *v[i];
        if (s.count == 1 && h.size() == 1) continue;
        if (s.count > 1 && h.size() == s.count) {
            found[n[i]] = h[s.nth];
        } else if (h.size() > 1) {
            std::string line = "  ambiguous " + n[i] + ":";
            for (uint32_t a : h) line += " " + Hex(a);
            report.push_back(line);
        }
    }
}

// one address claimed by several names: keep the one whose callees' callees also match
void DropSharedClaims(const Image& img, const std::vector<const Sig*>& v, const std::vector<std::string>& n,
                      std::map<std::string, uint32_t>& found, std::vector<std::string>& report) {
    std::map<uint32_t, std::vector<size_t>> claims;
    for (size_t i = 0; i < v.size(); i++)
        if (found.count(n[i])) claims[found[n[i]]].push_back(i);
    for (auto& [va, who] : claims) {
        if (who.size() < 2) continue;
        std::vector<size_t> ok;
        std::string line = "  " + Hex(va) + " claimed by";
        for (size_t i : who) {
            line += " " + n[i];
            if (img.CallsMatch(va, *v[i], true)) ok.push_back(i);
        }
        for (size_t i : who)
            if (ok.size() != 1 || ok[0] != i) found.erase(n[i]);
        report.push_back(line + (ok.size() == 1 ? ", kept " + n[ok[0]] : ", dropped all"));
    }
}

// XAPI keeps the last error and the running fiber in thread-local words whose offsets each title's linker picks
// (4, 8 and 0x18 are known). Each complete body is compared as if this title used the offset its signature was made
// with; every other byte still has to match.
void AlignThreadLocalWords(Image& img, const SigFile& sf) {
    constexpr int kAny = -1;
    using Body = std::vector<int>;
    auto join = [](std::initializer_list<Body> parts) {
        Body all;
        for (auto& part : parts) all.insert(all.end(), part.begin(), part.end());
        return all;
    };
    // movzx eax, fs:[24h]; cmp al, 2; jnb; mov eax, fs:[28h]
    const Body head{0x64, 0x0F, 0xB6, 0x05, 0x24, 0, 0, 0, 0x3C, 0x02, 0x73, 0x06, 0x64, 0xA1, 0x28, 0, 0, 0};
    const Body thread{0x64, 0x8B, 0x0D, 4, 0, 0, 0};  // mov ecx, fs:[4]
    const Body index{0xA1, kAny, kAny, kAny, kAny};   // mov eax, [tls index]
    const Body block{0x8B, 0x04, 0x81};               // mov eax, [ecx+eax*4]
    const Body any(4, kAny);

    struct Word {
        const char* signature;       // the body whose signature tells the offset
        std::vector<Body> bodies;    // that body first
        std::vector<std::vector<size_t>> at;  // byte offsets of the displacement in each
    };
    const Word words[] = {
        {"Xapi_SetLastError",
         {join({head, thread, index, block, {0x8B, 0x4C, 0x24, 0x04, 0x89, 0x88}, any, {0xC2, 4, 0}}),
          join({head, index, thread, block, {0x8B, 0x80}, any, {0xC3}})},
         {{39}, {35}}},
        {"SwitchToFiber",
         {join({{0x8B, 0x15}, any, thread, {0x8B, 0x44, 0x24, 0x04, 0x55, 0x56, 0x57, 0x53, 0x64, 0xFF, 0x35, 0, 0, 0, 0,
                 0x8B, 0x14, 0x91, 0x8B, 0x8A}, any, {0x89, 0x61, 0x0C, 0x8B, 0x60, 0x0C, 0x89, 0x82}, any,
                {0x64, 0x8F, 0x05, 0, 0, 0, 0, 0x5B, 0x5F, 0x5E, 0x5D, 0xC2, 4, 0}})},
         {{0x21, 0x2D}}},
    };
    auto matches = [](const Image::Code& c, size_t at, const Body& body) {
        if (!c.start[at] || c.b.size() - at < body.size()) return false;
        for (size_t i = 0; i < body.size(); i++)
            if (body[i] != kAny && c.b[at + i] != body[i]) return false;
        return true;
    };
    auto place = [](Image::Code& c, size_t at, const std::vector<size_t>& offsets, uint32_t slot) {
        for (size_t offset : offsets)
            for (size_t i = 0; i < 4; i++) c.m[at + offset + i] = uint8_t(slot >> (i * 8));
    };
    bool changed = false;
    for (const Word& word : words) {
        const Body& lead = word.bodies[0];
        const auto sig = sf.symbols.find(word.signature);
        if (sig == sf.symbols.end() || sig->second.len != lead.size()) continue;
        std::optional<uint32_t> slot;
        for (auto& c : img.code)
            for (size_t at = 0; at < c.b.size(); at++) {
                if (!matches(c, at, lead)) continue;
                const auto original = std::vector<uint16_t>(c.m.begin() + at, c.m.begin() + at + lead.size());
                for (uint32_t wanted = 0; wanted < 0x1000 && !slot; wanted += 4) {
                    place(c, at, word.at[0], wanted);
                    uint64_t hash = 0;
                    for (size_t i = 0; i < lead.size(); i++) hash = hash * kMul + c.m[at + i] + 1;
                    if (hash == sig->second.hash) slot = wanted;
                }
                if (!slot) std::copy(original.begin(), original.end(), c.m.begin() + at);
                else place(c, at, word.at[0], *slot);
            }
        if (!slot) continue;
        changed = true;
        for (size_t other = 1; other < word.bodies.size(); other++)
            for (auto& c : img.code)
                for (size_t at = 0; at < c.b.size(); at++)
                    if (matches(c, at, word.bodies[other])) place(c, at, word.at[other], *slot);
    }
    if (changed) img.HashMasks();
}

// A byte match at an address the image's own .XTLID list gives to other export ids, and not to this row's id, is
// another function with the same code: the stream's SetEG and SetLFO wrappers compile to the same thunk, and a
// title that links only SetEG has its id there.
void DropExportConflicts(const Image& img, const std::vector<const Sig*>& v, const std::vector<std::string>& n,
                         std::map<std::string, uint32_t>& found, std::vector<std::string>& report) {
    std::map<uint32_t, std::set<uint32_t>> ids;
    for (auto& [id, va] : img.Exports())
        if (id) ids[va].insert(id);
    for (size_t i = 0; i < v.size(); i++) {
        auto it = found.find(n[i]);
        if (it == found.end() || !v[i]->xtlid) continue;
        auto at = ids.find(it->second);
        if (at == ids.end() || at->second.count(v[i]->xtlid)) continue;
        std::string line = "  " + Hex(it->second) + " is .XTLID";
        for (uint32_t id : at->second) line += " " + Hex(id);
        report.push_back(line + ", not " + n[i] + "'s " + Hex(v[i]->xtlid) + ", dropped");
        found.erase(it);
    }
}

std::map<std::string, uint32_t> FindByBytes(const Image& img, SigFile& sf, std::vector<std::string>& report) {
    std::vector<const Sig*> v;
    std::vector<std::string> n;
    for (auto* m : {&sf.symbols, &sf.anchors})
        for (auto& [k, s] : *m) {
            if (!s.len) continue;
            v.push_back(&s);
            n.push_back(k);
        }
    auto hits = img.Find(v);
    std::map<std::string, uint32_t> found;
    ResolveHits(v, n, hits, found, report);
    DropSharedClaims(img, v, n, found, report);
    DropExportConflicts(img, v, n, found, report);
    return found;
}

// every [symbols] name: its address found by bytes, else by .XTLID, else 0
std::map<std::string, uint32_t> NameSymbols(const Image& img, SigFile& sf,
                                            const std::map<std::string, uint32_t>& found,
                                            std::vector<std::string>& report) {
    std::map<std::string, uint32_t> symbols;
    for (auto& k : sf.names) symbols[k] = sf.symbols.count(k) && found.count(k) ? found.at(k) : 0;
    for (auto& [k, va] : symbols)
        for (auto& [id, eva] : img.Exports())
            if (!va && id && sf.symbols.count(k) && sf.symbols[k].xtlid == id) {
                va = eva;
                report.push_back("  " + k + " found by .XTLID " + Hex(id));
            }
    return symbols;
}

// every known start, sorted, as a bound for function extents
std::vector<uint32_t> Bounds(const Image& img, const std::map<std::string, uint32_t>& symbols) {
    std::vector<uint32_t> bounds(img.calls);
    for (auto& [k, va] : symbols)
        if (va) bounds.push_back(va);
    std::sort(bounds.begin(), bounds.end());
    return bounds;
}

// the ranges found functions cover, start to end
std::map<uint32_t, uint32_t> Claimed(const SigFile& sf, const std::map<std::string, uint32_t>& found,
                                     const std::map<std::string, uint32_t>& symbols) {
    std::map<uint32_t, uint32_t> claimed;
    for (auto& [k, va] : found) claimed[va] = va + (sf.symbols.count(k) ? sf.symbols.at(k) : sf.anchors.at(k)).len;
    for (auto& [k, va] : symbols)
        if (va) claimed.insert({va, va + 1});
    return claimed;
}

Sig ShapeAt(const Image& img, const std::vector<uint32_t>& bounds, uint32_t va) {
    Sig s;
    auto c = img.CodeAt(va);
    if (c) img.Trace(va, ExtentBefore(img, *c, va, bounds), s);
    return s;
}

// best and runner up score; who is a start index in by_name and a name index in by_start
struct Rank {
    double best = 0;
    double next = 0;
    size_t who = 0;
    void Add(double v, size_t w) {
        if (v > best) {
            next = best;
            best = v;
            who = w;
        } else {
            next = std::max(next, v);
        }
    }
};

// symbols with enough constants to be matched by them
std::vector<std::string> ConstantNamed(const SigFile& sf) {
    std::vector<std::string> named;
    for (auto& [k, s] : sf.symbols)
        if (s.match_constants && s.k.size() >= kMinConstants) named.push_back(k);
    return named;
}

// unclaimed starts per section of a missing symbol with enough constants
std::map<std::string, std::vector<std::pair<uint32_t, Sig>>> UnclaimedStarts(
    const Image& img, const SigFile& sf, const std::map<std::string, uint32_t>& symbols,
    const std::vector<uint32_t>& bounds, const std::map<uint32_t, uint32_t>& claimed) {
    std::map<std::string, std::vector<std::pair<uint32_t, Sig>>> starts;
    // symbols holds every sf.symbols name, so at() never throws
    for (auto& [k, s] : sf.symbols)
        if (s.match_constants && s.k.size() >= kMinConstants && !symbols.at(k)) starts[s.sec];
    for (uint32_t va : img.Starts()) {
        auto c = img.CodeAt(va);
        auto it = claimed.upper_bound(va);
        bool unclaimed = it == claimed.begin() || va >= std::prev(it)->second;
        if (starts.count(c->name) && unclaimed) starts[c->name].push_back({va, ShapeAt(img, bounds, va)});
    }
    return starts;
}

void ScoreStarts(SigFile& sf, const std::vector<std::string>& named,
                 const std::map<std::string, std::vector<std::pair<uint32_t, Sig>>>& starts,
                 std::vector<Rank>& by_name, std::map<uint32_t, Rank>& by_start) {
    for (size_t i = 0; i < named.size(); i++) {
        auto& s = sf.symbols[named[i]];
        if (!starts.count(s.sec)) continue;
        auto& c = starts.at(s.sec);
        for (size_t j = 0; j < c.size(); j++) {
            double score = Similar(s.k, c[j].second.k);
            by_name[i].Add(score, j);
            by_start[c[j].first].Add(score, i);
        }
    }
}

// symbols found, but not by their bytes
std::set<std::string> Loose(const std::map<std::string, uint32_t>& symbols,
                            const std::map<std::string, uint32_t>& found) {
    std::set<std::string> loose;
    for (auto& [k, va] : symbols)
        if (va && !found.count(k)) loose.insert(k);
    return loose;
}

// addresses of the missing symbols whose constants match one unclaimed start
std::map<std::string, uint32_t> FindByConstants(const Image& img, SigFile& sf,
                                                const std::map<std::string, uint32_t>& symbols,
                                                const std::vector<uint32_t>& bounds,
                                                const std::map<uint32_t, uint32_t>& claimed,
                                                std::vector<std::string>& report) {
    std::vector<std::string> named = ConstantNamed(sf);
    auto starts = UnclaimedStarts(img, sf, symbols, bounds, claimed);
    std::vector<Rank> by_name(named.size());
    std::map<uint32_t, Rank> by_start;
    ScoreStarts(sf, named, starts, by_name, by_start);
    std::map<std::string, uint32_t> matches;
    for (size_t i = 0; i < named.size(); i++) {
        auto& r = by_name[i];
        if (symbols.at(named[i]) || r.best < kAccept || r.best - r.next < kLead) continue;
        uint32_t va = starts[sf.symbols[named[i]].sec][r.who].first;
        // accepted only when the start's own best match is this name, by kLead too
        auto& rival = by_start[va];
        if (rival.who != i || rival.best - rival.next < kLead) continue;
        matches[named[i]] = va;
        char b[16];
        std::snprintf(b, sizeof b, "%.2f", r.best);
        report.push_back("  " + named[i] + " found by constants (" + b + ") at " + Hex(va));
    }
    return matches;
}

std::string Convention(const Sig& s) {
    std::string r = s.regs ? "reads " + Regs(s.regs) : "reads no register";
    for (size_t i = 0; i < s.ret.size(); i++) r += (i ? " or " : ", pops ") + std::to_string(s.ret[i]);
    return r + (s.ret.empty() ? ", leaves by jump" : "");
}

constexpr uint32_t kSlotBytes = 4;  // one stack argument

// stack slots plus entry registers of the reference, when it has one ret size
size_t ArgCount(const Sig& s) {
    if (s.ret.size() != 1) return 0;
    size_t args = s.ret[0] / kSlotBytes;  // when the reference tells
    for (int i = 0; i < kRegCount; i++) args += s.regs >> i & 1;
    return args;
}

// A recognized one-input routine has only one possible argument order. Never
// choose an order for multiple inputs, inconsistent returns or unknown tails.
std::optional<std::string> SingleArgumentLocation(const Sig& reference, const Sig& candidate) {
    if (!reference.shape || !candidate.shape || reference.ret.size() != 1 || candidate.ret.size() != 1 ||
        reference.ret[0] % kSlotBytes || candidate.ret[0] % kSlotBytes ||
        (reference.regs | candidate.regs) & (1 << 4) ||
        ArgCount(reference) != 1 || ArgCount(candidate) != 1) return {};
    if (candidate.ret[0] == kSlotBytes && !candidate.regs) return "stack";
    if (candidate.ret[0]) return {};
    for (int i = 0; i < kRegCount; ++i)
        if (candidate.regs == (1 << i)) return kRegs[i];
    return {};
}

struct AbiDataMember {
    DataRef location;
    uint32_t member_offset=0;
};
struct AbiDataRef {
    DataRef location;
    uint32_t bytes=0, member_offset=0;
    std::vector<AbiDataMember> same_base;
};
struct AbiVariant {
    Sig signature;
    std::vector<std::string> locations;
    std::map<std::string, AbiDataRef> data;
    bool require_abi_map=false;
};
using AbiVariants = std::map<std::string, std::vector<AbiVariant>>;

// These are reviewed SDK-library identities, never title addresses. Match the
// complete relocated body and its two recorded callee levels before using a map.
bool ReadAbiVariants(const fs::path& path, const SigFile& reference, AbiVariants& variants) {
    if (!fs::exists(path)) return true;
    auto parsed = ParseToml(path);
    if (!parsed) return false;
    auto fail = [&](std::string name) {
        std::fprintf(stderr, "%s: invalid ABI variant %s\n", path.string().c_str(), name.c_str());
        return false;
    };
    if ((*parsed)["schema"].value_or(int64_t(0)) != 1 || !(*parsed)["symbols"].as_table()) return fail("schema");
    for (auto& [key, node] : *(*parsed)["symbols"].as_table()) {
        const std::string name(key.str());
        auto entries = node.as_array();
        auto ref = reference.symbols.find(name);
        if (!entries || entries->empty() || ref == reference.symbols.end() || !ref->second.shape ||
            ref->second.ret.size() != 1 || ref->second.ret[0] % kSlotBytes) return fail(name);
        for (auto& entry : *entries) {
            auto table = entry.as_table();
            if (!table) return fail(name);
            AbiVariant variant{ReadSig(*table), {}, {}};
            variant.signature.deep = true;
            if(auto node=(*table)["require_abi_map"]){
                auto value=node.value<bool>();if(!value)return fail(name);
                variant.require_abi_map=*value;
            }
            auto locations = (*table)["abi"].as_array();
            const auto& sig = variant.signature;
            // A viewport entry is no API argument: a stack slot the reviewed library added for the viewport it applies.
            const auto api_arguments = !locations ? 0 : std::count_if(locations->begin(), locations->end(),
                [](auto& location) { return location.template value<std::string>() != "viewport"; });
            if (!locations || size_t(api_arguments) != ArgCount(ref->second) || size_t(api_arguments) + 1 < locations->size() ||
                !sig.len || !sig.hash ||
                sig.sec.empty() || !sig.shape || sig.ret.size() != 1 || sig.ret[0] % kSlotBytes) return fail(name);
            uint32_t stack = 0;
            uint8_t registers = 0;
            for (auto& location : *locations) {
                auto value = location.value<std::string>();
                if (!value) return fail(name);
                if (*value == "unused") { /* Reviewed LTCG argument elision; no input storage. */ }
                else if (*value == "stack" || *value == "viewport") stack += kSlotBytes;
                else {
                    int bit = -1;
                    for (int i = 0; i < kRegCount; ++i) if (i != 4 && *value == kRegs[i]) bit = i;
                    if (bit < 0 || (registers & (1 << bit))) return fail(name);
                    registers |= uint8_t(1 << bit);
                }
                variant.locations.push_back(*value);
            }
            if (stack != sig.ret[0] || registers != sig.regs) return fail(name);
            if (auto data = (*table)["data"].as_table())
                for (auto& [field_key, field_node] : *data) {
                    const std::string field(field_key.str());
                    auto spec = field_node.as_table();
                    auto canonical = reference.data.find(field);
                    if (!spec || canonical == reference.data.end()) return fail(field);
                    const auto& declared = canonical->second;
                    if (declared.in != name && std::find(declared.variant_sources.begin(),
                        declared.variant_sources.end(), name) == declared.variant_sources.end()) return fail(field);
                    auto index = (*spec)["insn"].value<int64_t>();
                    auto bytes = (*spec)["bytes"].value<int64_t>();
                    auto operand = (*spec)["op"].value<std::string>();
                    if (!index || *index < 0 || uint64_t(*index) >= sig.len || !bytes || *bytes <= 0 || *bytes > 65536 ||
                        !operand || (*operand != "imm" && *operand != "disp")) return fail(field);
                    uint32_t member_offset = 0;
                    if (auto node = (*spec)["member_offset"]) {
                        const auto integer = node.as_integer();
                        if (!integer || integer->get() < 0 || integer->get() >= *bytes) return fail(field);
                        member_offset = uint32_t(integer->get());
                    }
                    DataRef location{name, uint32_t(*index), *operand == "imm"};
                    location.read_only = declared.read_only;
                    AbiDataRef proof{std::move(location), uint32_t(*bytes), member_offset, {}};
                    if (auto node = (*spec)["same_base"]) {
                        auto members = node.as_array();
                        if (!members || members->empty() || members->size() > 32) return fail(field);
                        std::set<std::tuple<uint32_t, bool, uint32_t>> seen{
                            {proof.location.insn, proof.location.imm, member_offset}};
                        for (auto& member : *members) {
                            auto table = member.as_table();
                            if (!table) return fail(field);
                            auto index = (*table)["insn"].as_integer();
                            auto operand = (*table)["op"].value<std::string>();
                            if (!index || index->get() < 0 || uint64_t(index->get()) >= sig.len ||
                                !operand || (*operand != "imm" && *operand != "disp")) return fail(field);
                            uint32_t offset = 0;
                            if (auto node = (*table)["member_offset"]) {
                                auto integer = node.as_integer();
                                if (!integer || integer->get() < 0 || integer->get() >= *bytes) return fail(field);
                                offset = uint32_t(integer->get());
                            }
                            DataRef alias{name, uint32_t(index->get()), *operand == "imm"};
                            alias.read_only = declared.read_only;
                            if (!seen.emplace(alias.insn, alias.imm, offset).second) return fail(field);
                            proof.same_base.push_back({std::move(alias), offset});
                        }
                    }
                    variant.data[field] = std::move(proof);
                }
            variants[name].push_back(std::move(variant));
        }
    }
    return true;
}

// A trace keeps an address-range operand as a constant only when it points into the traced image's .text
// from a library section, so identical bytes in two titles can list different ones (0xE0000 lies in the
// .text of Project Gotham Racing but not of its demo launcher). Constants outside that range must match
// exactly; each reviewed one inside it must still be an operand of the candidate, kept as a constant or not.
bool SameConstants(const Sig& candidate, std::vector<uint32_t> reviewed) {
    std::vector<uint32_t> exact, operands = candidate.addresses, wanted, required;
    for (uint32_t v : candidate.k) (IsAddr(v) ? operands : exact).push_back(v);
    std::sort(reviewed.begin(), reviewed.end());
    for (uint32_t v : reviewed) (IsAddr(v) ? required : wanted).push_back(v);
    std::sort(operands.begin(), operands.end());
    return exact == wanted && std::includes(operands.begin(), operands.end(), required.begin(), required.end());
}

bool MatchesAbiVariant(const Image& img, const std::vector<uint32_t>& bounds,
                       uint32_t va, const Sig& candidate, const AbiVariant& variant) {
    auto code = img.CodeAt(va);
    const auto& sig = variant.signature;
    return code && code->name == sig.sec && ExtentBefore(img, *code, va, bounds) == sig.len &&
        candidate.regs == sig.regs && candidate.ret == sig.ret && SameConstants(candidate, sig.k) &&
        img.Hash(va, sig.len) == sig.hash && img.CallsMatch(va, sig, true);
}

// A missing symbol can be recovered only from one complete reviewed variant.
void FindAbiVariantSymbols(const Image& img, const AbiVariants& variants,
                          std::map<std::string, uint32_t>& symbols, std::set<std::string>& loose,
                          std::vector<std::string>& report) {
    for (const auto& [name, entries] : variants) {
        if (symbols.at(name)) continue;
        std::vector<const Sig*> signatures;
        for (const auto& entry : entries) signatures.push_back(&entry.signature);
        auto hits = img.Find(signatures);
        std::set<uint32_t> addresses;
        for (const auto& group : hits) addresses.insert(group.begin(), group.end());
        if (addresses.size() != 1) continue;
        const uint32_t va = *addresses.begin();
        if (std::any_of(symbols.begin(), symbols.end(), [&](const auto& row) { return row.second == va; })) continue;
        const auto bounds = Bounds(img, symbols);
        const Sig candidate = ShapeAt(img, bounds, va);
        bool verified = false;
        for (const auto& entry : entries) verified |= MatchesAbiVariant(img, bounds, va, candidate, entry);
        if (!verified) continue;
        symbols[name] = va;
        loose.insert(name);
        report.push_back("  " + name + " found by reviewed SDK variant at " + Hex(va));
    }
}

bool ResolveAbiVariantData(const Image& img, const std::vector<uint32_t>& bounds,
                          const AbiVariants& variants, const std::map<std::string, uint32_t>& symbols,
                          std::map<std::string, uint32_t>& data, std::vector<std::string>& report) {
    for (const auto& [name, entries] : variants) {
        const uint32_t va = symbols.at(name);
        if (!va) continue;
        const Sig candidate = ShapeAt(img, bounds, va);
        for (const auto& entry : entries) {
            if (!MatchesAbiVariant(img, bounds, va, candidate, entry)) continue;
            for (const auto& [field, spec] : entry.data) {
                const auto member = img.Operand(va, entry.signature.len, spec.location);
                // An instruction can name one member of a known record. Recover
                // its base before checking the complete record and other anchors.
                const auto value = member && *member >= spec.member_offset ?
                    std::optional<uint32_t>(*member - spec.member_offset) : std::nullopt;
                const auto section = value ? img.x.SectionAt(*value) : nullptr;
                const bool readable = spec.location.read_only;
                if (!section || (!readable && !(section->flags & xbe::kWritable)) ||
                    uint64_t(*value) + spec.bytes > uint64_t(section->va) + section->vsize ||
                    (readable && uint64_t(*value) + spec.bytes > uint64_t(section->va) + section->rsize) ||
                    (data.at(field) && data.at(field) != *value)) {
                    report.push_back("  conflicting or invalid reviewed data reference: " + field);
                    return false;
                }
                // Relocation masks hide addresses in the body fingerprint. Every
                // reviewed member must independently recover the same record.
                for (const auto& alias : spec.same_base) {
                    const auto member = img.Operand(va, entry.signature.len, alias.location);
                    if (!member || *member < alias.member_offset || *member - alias.member_offset != *value) {
                        report.push_back("  conflicting or invalid reviewed data reference: " + field + " (same_base)");
                        return false;
                    }
                }
                data[field] = *value;
                report.push_back("  " + field + " verified SDK data reference at " + Hex(*value));
            }
        }
    }
    return true;
}

std::optional<std::vector<std::string>> VerifiedArgumentLocations(
    const Image& img, const std::vector<uint32_t>& bounds, uint32_t va,
    const Sig& candidate, const std::vector<AbiVariant>& variants) {
    std::optional<std::vector<std::string>> result;
    for (const auto& variant : variants) {
        if (!MatchesAbiVariant(img, bounds, va, candidate, variant)) continue;
        if (result && *result != variant.locations) return {}; // Conflicting reviewed maps stay unresolved.
        result = variant.locations;
    }
    return result;
}

// a different ret size or other entry registers than the reference: arguments moved
std::map<std::string, std::string> CheckConventions(const Image& img, const std::vector<uint32_t>& bounds,
                                                    SigFile& sf, const std::map<std::string, uint32_t>& symbols,
                                                    const std::set<std::string>& loose,
                                                    const AbiVariants& variants,
                                                    std::vector<std::string>& report) {
    std::map<std::string, std::string> abi;
    // Private library entries may have a nonstandard canonical ABI too.
    // Such bindings require complete reviewed proof even when register masks
    // and return-pop sizes happen to match the reference.
    for(const auto&[name,entries]:variants){
        if(!std::any_of(entries.begin(),entries.end(),[](const auto&v){return v.require_abi_map;}))continue;
        const auto at=symbols.find(name);if(at==symbols.end()||!at->second)continue;
        const auto candidate=ShapeAt(img,bounds,at->second);
        const auto locations=VerifiedArgumentLocations(img,bounds,at->second,candidate,entries);
        abi[name]="[";
        const auto count=locations?locations->size():ArgCount(sf.symbols.at(name));
        for(size_t i=0;i<count;++i){if(i)abi[name]+=", ";abi[name]+="\""+(locations?(*locations)[i]:std::string("?"))+"\"";}
        abi[name]+="]";
        report.push_back("  "+name+" at "+Hex(at->second)+(locations?" mandatory full-body ABI verified":" mandatory ABI unresolved;native binding requires review"));
    }
    for (auto& k : loose) {
        if(abi.count(k))continue;
        auto& s = sf.symbols[k];
        Sig c = ShapeAt(img, bounds, symbols.at(k));
        // a function that leaves by jump does not tell its stack bytes
        bool same_ret = c.ret == s.ret || c.ret.empty() || s.ret.empty();
        bool same_convention = c.regs == s.regs && same_ret;
        if (!s.shape || same_convention) continue;
        auto known = variants.find(k);
        if (known != variants.end())
            if (auto locations = VerifiedArgumentLocations(img, bounds, symbols.at(k), c, known->second)) {
                abi[k] = "[";
                for (size_t i = 0; i < locations->size(); ++i)
                    abi[k] += (i ? ", \"" : "\"") + (*locations)[i] + "\"";
                abi[k] += "]  # verified SDK body and callees";
                report.push_back("  " + k + " at " + Hex(symbols.at(k)) + " verified full-body ABI variant");
                continue;
            }
        if (auto location = SingleArgumentLocation(s, c)) {
            abi[k] = "[\"" + *location + "\"]  # automatically resolved sole input";
            report.push_back("  " + k + " at " + Hex(symbols.at(k)) +
                             " single-argument ABI resolved automatically: " + *location);
            continue;
        }
        size_t args = ArgCount(s);
        abi[k] = "[\"?\"";
        for (size_t i = 1; i < args; i++) abi[k] += ", \"?\"";
        abi[k] += "]  # " + Convention(c);
        if (abi.size() == 1)
            report.push_back("  convention differs from the reference, prove each argument order by hand and write it in [abi]:");
        report.push_back("    " + k + " at " + Hex(symbols.at(k)) + " " + Convention(c) +
                         "; reference " + Convention(s));
    }
    return abi;
}

Sig* SigNamed(SigFile& sf, const std::string& name) {
    if (sf.symbols.count(name)) return &sf.symbols[name];
    if (sf.anchors.count(name)) return &sf.anchors[name];
    return nullptr;
}

std::map<std::string, uint32_t> ResolveData(const Image& img, SigFile& sf,
                                            const std::map<std::string, uint32_t>& found,
                                            const std::set<std::string>& loose, std::vector<std::string>& report) {
    std::map<std::string, uint32_t> data;
    for (auto& [k, d] : sf.data) {
        data[k] = 0;
        Sig* sig = SigNamed(sf, d.in);
        if (sig && found.count(d.in)) data[k] = img.Operand(found.at(d.in), sig->len, d).value_or(0);
        for (auto& [id, va] : img.Exports())
            if (!data[k] && d.xtlid && id == d.xtlid) data[k] = va;
        // an instruction index only holds in a function the bytes found
        if (!data[k] && loose.count(d.in))
            report.push_back("  " + k + " not read from " + d.in + ", which the bytes did not find");
    }
    return data;
}

// Identical reference-count methods can occur in several SDK classes. Resolve
// the stream's methods through its independently byte-identified constructor
// and all seven XMediaObject slots, never by candidate/address order.
void FindStreamReferenceMethods(const Image& img,const SigFile& sf,
    const std::map<std::string,uint32_t>& data,std::map<std::string,uint32_t>& found,
    std::map<std::string,uint32_t>& symbols,const std::set<std::string>& loose,
    std::vector<std::string>& report) {
    const auto ctor=found.find("CDirectSoundStream_Constructor");
    const auto constructor=sf.anchors.find("CDirectSoundStream_Constructor");
    const auto ref=sf.data.find("DSound_StreamVtable");
    const auto table=data.find("DSound_StreamVtable");
    if(ctor==found.end()||constructor==sf.anchors.end()||
       loose.count("CDirectSoundStream_Constructor")||ref==sf.data.end()||
       ref->second.in!="CDirectSoundStream_Constructor"||table==data.end()||
       !table->second||(table->second&3)||
       !img.CallsMatch(ctor->second,constructor->second,true))return;
    const auto* section=img.x.SectionAt(table->second);
    if(!section||uint64_t(table->second)+28>uint64_t(section->va)+std::min(section->vsize,section->rsize))return;
    const char* names[]={"CDirectSoundStream_AddRef","CDirectSoundStream_Release",
        "CDirectSoundStream_GetInfo","CDirectSoundStream_GetStatus","CDirectSoundStream_Process",
        "CDirectSoundStream_Discontinuity","CDirectSoundStream_Flush"};
    uint32_t methods[7]{};std::set<uint32_t> unique;
    for(unsigned i=0;i<7;++i) {
        methods[i]=img.x.U32(section->raw+table->second-section->va+i*4);
        const auto sig=sf.symbols.find(names[i]);const auto existing=symbols.find(names[i]);
        const auto* code=img.CodeAt(methods[i]);
        if(sig==sf.symbols.end()||existing==symbols.end()||!unique.insert(methods[i]).second||
           !code||code->name!=sig->second.sec||
           img.Hash(methods[i],sig->second.len)!=sig->second.hash||
           !img.CallsMatch(methods[i],sig->second,true)||
           (existing->second&&existing->second!=methods[i]))return;
        if(i>=2&&(!found.count(names[i])||loose.count(names[i])||existing->second!=methods[i]))return;
        Sig actual;img.Trace(methods[i],sig->second.len,actual);
        if(actual.ret!=sig->second.ret||actual.regs!=sig->second.regs)return;
        for(const auto& [name,value]:symbols)if(value==methods[i]&&name!=names[i])return;
    }
    for(unsigned i=0;i<2;++i)if(!symbols.at(names[i])) {
        symbols[names[i]]=found[names[i]]=methods[i];
        report.push_back("  "+std::string(names[i])+" verified stream constructor/vtable and complete body at "+Hex(methods[i]));
    }
}


// Recognize one inline writer shape using existing strict library/data results.
// Do not infer an ABI from a name or install a runtime override here.
void FindInlineConstantWriter(const Image& img,const fs::path& dir,
    const std::map<std::string,uint32_t>& data,const std::map<std::string,uint32_t>& found,
    const std::set<std::string>& loose,std::map<std::string,uint32_t>& symbols,
    std::vector<std::string>& report) {
    const char* name="TEMP_InlineVertexConstantWriter";
    const auto device=data.find("D3D_Device"),space=found.find("D3DDevice_MakeSpace");
    if(device==data.end() || !device->second || space==found.end() || !space->second ||
       loose.count("D3DDevice_MakeSpace")) return;
    uint32_t push=0,threshold=0;
    try {
        auto layout=toml::parse_file((dir/"layout.toml").string());
        auto p=layout["layout"]["CDevice_Push"].value<int64_t>();
        auto t=layout["layout"]["CDevice_PushThreshold"].value<int64_t>();
        if(!p || !t || *p<0 || *t<0 || uint64_t(*p)+device->second>UINT32_MAX ||
           uint64_t(*t)+device->second>UINT32_MAX) return;
        push=device->second+uint32_t(*p);threshold=device->second+uint32_t(*t);
    } catch(const toml::parse_error&) { return; }
    std::vector<uint32_t> matches;
    for(uint32_t va:img.calls) {
        auto* c=img.CodeAt(va);if(!c)continue;
        size_t offset=va-c->va;
        if(!c->start[offset] || c->b.size()-offset<temp_recomp::InlineConstantWriter::code_bytes)continue;
        auto bytes=std::span(c->b).subspan(offset,temp_recomp::InlineConstantWriter::code_bytes);
        auto match=temp_recomp::RecognizeInlineConstantWriter(bytes,va,push,threshold,space->second);
        if(match && img.CodeAt(match->large_reserve) &&
           std::binary_search(img.calls.begin(),img.calls.end(),match->large_reserve))matches.push_back(va);
    }
    if(matches.empty())return;
    if(matches.size()!=1) {
        report.push_back("  inline constant writer ambiguous; "+std::to_string(matches.size())+" strict candidates, no binding");return;
    }
    if(std::any_of(symbols.begin(),symbols.end(),[&](const auto& row){return row.second==matches[0];})) {
        report.push_back("  inline constant writer conflicts with a named function; no binding");return;
    }
    symbols[name]=matches[0];
    report.push_back("  "+std::string(name)+" "+Hex(matches[0])+" strict121-byte relocated shape and device dependencies; recognition only, native ABI/runtime not validated");
    // Companion reads cursor/threshold at device offsets0/4; reject other layouts.
    if(push!=device->second || uint64_t(threshold)!=uint64_t(device->second)+4)return;
    // Optional companion certification does not weaken the small-writer match.
    const auto cell=data.find("D3D_pDevice"),requested=found.find("D3D_MakeRequestedSpace");
    if(cell==data.end() || !cell->second || requested==found.end() || !requested->second ||
       loose.count("D3D_MakeRequestedSpace"))return;
    const auto* writer_code=img.CodeAt(matches[0]);
    auto writer=temp_recomp::RecognizeInlineConstantWriter(
        std::span(writer_code->b).subspan(matches[0]-writer_code->va,temp_recomp::InlineConstantWriter::code_bytes),
        matches[0],push,threshold,space->second);
    if(!writer)return;
    const auto* code=img.CodeAt(writer->large_reserve);if(!code)return;
    const size_t offset=writer->large_reserve-code->va;
    if(!code->start[offset] || code->b.size()-offset<temp_recomp::InlineConstantReserve::code_bytes)return;
    auto reserve=temp_recomp::RecognizeInlineConstantReserve(
        std::span(code->b).subspan(offset,temp_recomp::InlineConstantReserve::code_bytes),
        writer->large_reserve,cell->second,requested->second);
    if(!reserve || std::any_of(symbols.begin(),symbols.end(),[&](const auto& row){return row.second==reserve->entry;}))return;
    symbols["TEMP_ConstantLargeReserve"]=reserve->entry;
    report.push_back("  TEMP_ConstantLargeReserve "+Hex(reserve->entry)+" strict68-byte companion and device/allocation dependencies; existing-storage branch certification only");

}


// Automatic producer discovery only. Native binding is gated on separate ABI
// and gameplay validation; no game address or runtime override is installed.
void FindVertexAttributeWriters(const Image& img,
    const std::map<std::string,uint32_t>& data,const std::map<std::string,uint32_t>& found,
    const std::set<std::string>& loose,std::map<std::string,uint32_t>& symbols,
    std::vector<std::string>& report) {
    const auto device=data.find("D3D_pDevice"),space=found.find("D3DDevice_MakeSpace");
    if(device==data.end() || !device->second || space==found.end() || !space->second ||
       loose.count("D3DDevice_MakeSpace"))return;
    for(const auto& shape:temp_recomp::kVertexAttributeWriterShapes) {
        std::vector<uint32_t> matches;
        for(uint32_t va:img.calls) {
            auto* c=img.CodeAt(va);if(!c)continue;
            const size_t offset=va-c->va;
            if(!c->start[offset] || c->b.size()-offset<shape.code_bytes)continue;
            auto code=std::span(c->b).subspan(offset,shape.code_bytes);
            if(temp_recomp::RecognizeVertexAttributeWriter(code,va,device->second,space->second,shape))matches.push_back(va);
        }
        if(matches.empty())continue;
        if(matches.size()!=1) {
            report.push_back("  "+std::string(shape.symbol)+" ambiguous; no binding");continue;
        }
        if(std::any_of(symbols.begin(),symbols.end(),[&](const auto& row){return row.second==matches[0];})) {
            report.push_back("  "+std::string(shape.symbol)+" conflicts with a named function; no binding");continue;
        }
        symbols[shape.symbol]=matches[0];
        report.push_back("  "+std::string(shape.symbol)+" "+Hex(matches[0])+" strict relocated shape and device/refill dependencies; recognition only, native runtime not connected");
    }
}

// A native status operation replaces the recognized hardware-register poll.
void FindDeviceBusyQuery(const Image&img,const std::map<std::string,uint32_t>&data,
                         std::map<std::string,uint32_t>&symbols,std::vector<std::string>&report){
    const auto device=data.find("D3D_pDevice");if(device==data.end()||!device->second)return;
    std::vector<uint32_t>matches;
    for(uint32_t va:img.calls){auto*c=img.CodeAt(va);if(!c)continue;const size_t offset=va-c->va;
        if(!c->start[offset]||c->b.size()-offset<temp_recomp::kDeviceBusyQueryBytes)continue;
        if(temp_recomp::RecognizeDeviceBusyQuery(std::span(c->b).subspan(offset,temp_recomp::kDeviceBusyQueryBytes),va,device->second))matches.push_back(va);
    }
    if(matches.size()!=1){if(!matches.empty())report.push_back("  TEMP_DeviceBusyQuery ambiguous;no binding");return;}
    if(std::any_of(symbols.begin(),symbols.end(),[&](const auto&row){return row.second==matches[0];})){report.push_back("  TEMP_DeviceBusyQuery conflicts;no binding");return;}
    symbols["TEMP_DeviceBusyQuery"]=matches[0];
    report.push_back("  TEMP_DeviceBusyQuery "+Hex(matches[0])+" exact relocated47-byte query and independently resolved device global;native device-status operation");
}

// Recognition only: pair the entire data-acquire body with its wait companion.
// The SDK must identify both public dependencies by bytes, not fuzzy names.
void FindResourceDataAcquire(const Image& img,
    const std::map<std::string,uint32_t>& data,const std::map<std::string,uint32_t>& found,
    const std::set<std::string>& loose,std::map<std::string,uint32_t>& symbols,
    std::vector<std::string>& report) {
    const auto device=data.find("D3D_pDevice"),space=found.find("D3DDevice_MakeSpace"),time=found.find("D3D_BlockOnTime");
    if(device==data.end() || !device->second || space==found.end() || !space->second ||
       time==found.end() || !time->second || loose.count("D3DDevice_MakeSpace") || loose.count("D3D_BlockOnTime"))return;
    std::vector<uint32_t> matches;
    for(uint32_t va:img.calls) {
        auto* c=img.CodeAt(va);if(!c)continue;const size_t offset=va-c->va;
        if(!c->start[offset] || c->b.size()-offset<temp_recomp::ResourceDataAcquire::code_bytes)continue;
        auto code=std::span(c->b).subspan(offset,temp_recomp::ResourceDataAcquire::code_bytes);
        const uint32_t wait=va+62+temp_recomp::resource_acquire_detail::Word(code,58);
        auto* wc=img.CodeAt(wait);if(!wc || !std::binary_search(img.calls.begin(),img.calls.end(),wait))continue;
        const size_t wo=wait-wc->va;
        if(!wc->start[wo] || wc->b.size()-wo<temp_recomp::ResourceDataAcquire::wait_bytes)continue;
        auto wait_code=std::span(wc->b).subspan(wo,temp_recomp::ResourceDataAcquire::wait_bytes);
        if(temp_recomp::RecognizeResourceDataAcquire(code,va,wait_code,wait,device->second,space->second,time->second))matches.push_back(va);
    }
    if(matches.empty())return;
    if(matches.size()!=1) {report.push_back("  resource data acquire ambiguous; no binding");return;}
    if(std::any_of(symbols.begin(),symbols.end(),[&](const auto& row){return row.second==matches[0];})) {
        report.push_back("  resource data acquire conflicts with a named function; no binding");return;
    }
    auto* owner=img.CodeAt(matches[0]);
    auto bytes=std::span(owner->b).subspan(matches[0]-owner->va,temp_recomp::ResourceDataAcquire::code_bytes);
    const uint32_t wait=matches[0]+62+temp_recomp::resource_acquire_detail::Word(bytes,58);
    if(std::any_of(symbols.begin(),symbols.end(),[&](const auto&row){return row.second==wait;})) {
        report.push_back("  resource wait companion conflicts with a named function; no binding");return;
    }
    symbols["TEMP_ResourceDataAcquire"]=matches[0];
    symbols["TEMP_ResourceDataAcquireWait"]=wait;
    report.push_back("  TEMP_ResourceDataAcquire "+Hex(matches[0])+" strict relocated75+54-byte bodies and device/refill/two-wait dependencies; recognition only, native runtime not connected");
}

// This local census is deliberately separate from symbols/ABI configuration.
// Section sweep candidates may be unreachable or write ordinary data. They
// need control-flow, buffer/lifetime and runtime-use proofs before replacement.
bool WriteConstantHeaderCensus(const Image&img,const fs::path&path){
    if(path.empty())return true;
    if(fs::exists(path)||fs::is_symlink(path))return false;
    std::ofstream out(path,std::ios::binary);if(!out)return false;
    out<<"{\"schema\":1,\"status\":\"static_candidates_not_bound\",\"scope\":\"Decoded local header stores only; reachability, destination ownership, complete producer effects and runtime activity are unproven. No replacement installed.\",\"sites\":[";
    size_t count=0;
    std::set<uint32_t>entries=img.labels;entries.insert(img.calls.begin(),img.calls.end());entries.insert(img.x.entry);
    // Include long unconditional jumps too; the library fingerprint sweep's
    // labels intentionally tracks only conditional and short-branch targets.
    for(const auto&code:img.code)for(size_t offset=0;offset<code.b.size();++offset){
        ZydisDecodedInstruction in;
        if(code.start[offset]&&img.DecodeAt(code,offset,in)&&in.raw.imm[0].is_relative&&
           (in.meta.category==ZYDIS_CATEGORY_CALL||in.meta.category==ZYDIS_CATEGORY_COND_BR||in.meta.category==ZYDIS_CATEGORY_UNCOND_BR))
            entries.insert(Image::Target(code.va+uint32_t(offset),in));
    }
    for(const auto&code:img.code)for(size_t offset=0;offset<code.b.size();++offset){
        if(!code.start[offset])continue;
        const auto match=temp_recomp::RecognizeInlineConstantHeader(img.dec,std::span(code.b).subspan(offset));
        if(!match)continue;
        const uint32_t begin=code.va+uint32_t(offset),end=begin+match->bytes;
        // Never infer a three-operation expression across an incoming branch
        // or call. Single stores have no interior instruction boundary.
        auto entry=entries.upper_bound(begin);
        if(entry!=entries.end()&&*entry<end)continue;
        if(count++)out<<',';
        out<<"{\"begin\":"<<begin<<",\"store\":"<<begin+match->store_offset<<",\"end\":"<<end
           <<",\"words\":"<<match->words<<",\"word_shift\":"<<match->word_shift<<",\"kind\":\""<<(match->words?"fixed_count":"dynamic_count")<<"\"}";
    }
    out<<"],\"count\":"<<count<<"}\n";return bool(out);
}

void PrintScan(const xbe::Image& x, const std::map<std::string, uint32_t>& symbols,
               const std::map<std::string, uint32_t>& data, const std::vector<std::string>& report) {
    size_t functions_found = 0;
    size_t data_found = 0;
    std::string miss;
    for (auto& [k, va] : symbols) {
        functions_found += va != 0;
        if (!va) miss += " " + k;
    }
    for (auto& [k, va] : data) {
        data_found += va != 0;
        if (!va) miss += " " + k;
    }
    std::fprintf(stderr, "  found %zu of %zu functions, %zu of %zu data\n", functions_found, symbols.size(),
                 data_found, data.size());
    for (auto& r : report) std::fprintf(stderr, "%s\n", r.c_str());
    if (!miss.empty())
        std::fprintf(stderr, "  missing (0, the host traps if the game calls one):%s\n", miss.c_str());
    for (auto& l : x.libraries)
        if (l.name.size() > 4 && l.name.compare(l.name.size() - 4, 4, "LTCG") == 0)
            std::fprintf(stderr, "  %s is link time code generated: check the functions found by constants and the missing ones by hand\n", l.name.c_str());
}

uint32_t Partitions(const Image& img) {
    constexpr uint32_t kFirstParts = 8;
    constexpr uint32_t kMaxParts = 256;
    constexpr uint64_t kPartBytes = 40000;
    // a partition may grow to 3 / 2 of kPartBytes before the count doubles
    constexpr uint32_t kSlackNum = 3;
    constexpr uint32_t kSlackDen = 2;
    uint64_t code = 0;
    for (auto& c : img.code) code += c.b.size();
    // doubled from 8 until a partition holds about 60 KB of code or less
    uint32_t parts = kFirstParts;
    while (parts < kMaxParts && code / kPartBytes > parts * kSlackNum / kSlackDen) parts *= 2;
    return parts;
}

std::string XbeTable(const fs::path& xbe_path, const xbe::Image& x, uint16_t build, bool link_time, const std::string& name,
                     uint32_t parts, const std::vector<std::string>& sections) {
    std::string s = "# Recompiler input for " + xbe_path.filename().string() + ", written by xbe_symbols\n\n[xbe]\n";
    s += "path = \"assets/" + xbe_path.filename().string() + "\"\n";
    s += "title = " + Hex(x.title_id) + "\nentry = " + Hex(x.entry) + "\nxdk = " + std::to_string(build) + "\n";
    if (link_time) s += "xdk_library = \"ltcg\"\n";
    s += "out = \"generated/" + name + "\"\n";
    s += "partitions = " + std::to_string(parts) + "\n";
    s += "code_sections = [";
    for (size_t i = 0; i < sections.size(); i++) s += (i ? ", \"" : "\"") + sections[i] + "\"";
    s += "]\n";
    return s;
}

std::string AbiTable(const std::map<std::string, std::string>& abi) {
    std::string s =
        "\n# argument locations in API order for functions a link time code generated library compiled with another\n"
        "# convention: a register (eax ebx ecx edx esi edi ebp) or \"stack\" for the next stack slot, which the callee pops\n"
        "[abi]\n";
    for (auto& [k, e] : abi) s += k + " = " + e + "\n";
    return s;
}

// Match the entire wrapper and ASCII body, preserving the original locale branch.
void FindCrtCaseCompare(const Image& img,std::map<std::string,uint32_t>& symbols,
    std::map<std::string,uint32_t>& data,std::vector<std::string>& report) {
    symbols["TEMP_CrtAsciiCompare"]=0;data["TEMP_CrtCompareLocale"]=0;
    std::vector<temp_recomp::CrtCaseCompare> matches;
    for(uint32_t va:img.calls) {
        auto* c=img.CodeAt(va);if(!c)continue;const size_t at=va-c->va;
        if(!c->start[at]||c->b.size()-at<temp_recomp::CrtCaseCompare::wrapper_bytes)continue;
        auto wrapper=std::span(c->b).subspan(at,temp_recomp::CrtCaseCompare::wrapper_bytes);
        if(wrapper[0]!=0x83||wrapper[1]!=0x3d)continue;
        const uint32_t tail=va+14+temp_recomp::crt_case_detail::Word(wrapper,10);
        auto* tc=img.CodeAt(tail);if(!tc)continue;const size_t ta=tail-tc->va;
        if(!tc->start[ta]||tc->b.size()-ta<temp_recomp::CrtCaseCompare::ascii_bytes)continue;
        auto match=temp_recomp::RecognizeCrtCaseCompare(wrapper,va,
            std::span(tc->b).subspan(ta,temp_recomp::CrtCaseCompare::ascii_bytes),tail);
        if(!match)continue;
        const auto* locale=img.x.SectionAt(match->locale);
        if(!locale||!(locale->flags&xbe::kWritable)||uint64_t(match->locale)+4>uint64_t(locale->va)+locale->vsize)continue;
        if(!img.CodeAt(match->locale_helper)||!std::binary_search(img.calls.begin(),img.calls.end(),match->locale_helper))continue;
        matches.push_back(*match);
    }
    if(matches.size()!=1) {
        if(!matches.empty())report.push_back("  CRT case comparison ambiguous; no native binding");
        return;
    }
    if(std::any_of(symbols.begin(),symbols.end(),[&](const auto& row){return row.second==matches[0].entry;})) {
        report.push_back("  CRT case comparison conflicts with a named function; no binding");return;
    }
    symbols["TEMP_CrtAsciiCompare"]=matches[0].entry;
    data["TEMP_CrtCompareLocale"]=matches[0].locale;
    report.push_back("  TEMP_CrtAsciiCompare "+Hex(matches[0].entry)+" strict relocated67+78-byte CRT bodies; native ASCII, original locale-sensitive branch");
}

// Retail images may omit .XTLID. Recover the gamepad's three connection words
// through the independently fingerprinted public API and its complete lookup
// leaf, then validate the initialized XPP descriptor table. No game addresses.
bool FindXppGamepadType(const Image& img,const SigFile& sf,
    const std::map<std::string,uint32_t>& found,const std::set<std::string>& loose,
    std::map<std::string,uint32_t>& data,std::vector<std::string>& report) {
    auto field=data.find("XPP_GamepadType");auto caller=found.find("XInputOpen");
    auto sig=sf.symbols.find("XInputOpen");
    if(field==data.end()||caller==found.end()||loose.count("XInputOpen")||sig==sf.symbols.end())return true;
    const auto calls=img.ExternalTargets(caller->second,sig->second.len);
    if(calls.empty())return true;
    const auto* code=img.CodeAt(calls[0]);
    if(!code||code->name!="XPP"||uint64_t(calls[0])-code->va+43>code->b.size())return true;
    const auto table=temp_recomp::RecognizeXppTypeLookup(std::span(code->b).subspan(calls[0]-code->va,43));
    if(!table)return true;
    auto initialized=[&](uint32_t address,uint32_t bytes,bool library) {
        const auto* s=img.x.SectionAt(address);
        return s&&(!library||s->name=="XPP")&&uint64_t(address)+bytes<=uint64_t(s->va)+s->rsize;
    };
    auto word=[&](uint32_t address) {const auto* s=img.x.SectionAt(address);return img.x.U32(s->raw+address-s->va);};
    if(!initialized(table->begin,table->end-table->begin,true))return true;
    uint32_t gamepad=0;
    for(uint32_t at=table->begin;at<table->end;at+=4) {
        const uint32_t descriptor=word(at);if(!descriptor)continue;
        if((descriptor&3)||!initialized(descriptor,20,true))return true;
        // Reviewed 5849 gamepad descriptor (other types, e.g. cockpit 0x103,
        // remain separate). The lookup compares the caller's type at +4.
        if(word(descriptor)!=0x401)continue;
        const uint32_t record=word(descriptor+4);
        const auto* s=img.x.SectionAt(record);
        if(gamepad||!record||(record&3)||!s||!(s->flags&xbe::kWritable)||
           !initialized(record,12,false)||
           (uint64_t(record)<uint64_t(descriptor)+20&&uint64_t(record)+12>descriptor)||
           (uint64_t(record)<table->end&&uint64_t(record)+12>table->begin)||
           word(record)||word(record+4)||word(record+8))return true;
        gamepad=record;
    }
    if(!gamepad)return true;
    if(field->second&&field->second!=gamepad) {
        report.push_back("  conflicting verified XPP_GamepadType reference");return false;
    }
    field->second=gamepad;
    report.push_back("  XPP_GamepadType verified XInputOpen lookup/table reference at "+Hex(gamepad));
    return true;
}

// D3D8LTCG is compiled per title: calling conventions, inlining and even the linked functions differ, so the rows of
// the ordinary library do not describe it. <build>/ltcg holds reviewed complete bodies for the one way such an image is
// supported, the library keeping its own device record. It is used only where the reviewed Direct3D_CreateDevice
// matches; every other link time code generated image keeps the ordinary tables.
bool UseLinkTimeLibrary(const Image& img, const fs::path& dir, SigFile& sf, AbiVariants& variants, bool& used) {
    constexpr const char* kSection = "D3D";
    used = false;
    const auto folder = dir / "ltcg";
    if (!fs::exists(folder / "signatures.toml") ||
        std::none_of(img.x.libraries.begin(), img.x.libraries.end(), [](auto& l) { return l.name == "D3D8LTCG"; }))
        return true;
    SigFile link;
    AbiVariants bodies;
    if (!LoadSigs(folder / "signatures.toml", link) || !ReadAbiVariants(folder / "abi-variants.toml", link, bodies)) return false;
    const auto create = bodies.find("Direct3D_CreateDevice");
    if (create == bodies.end()) return true;
    std::vector<const Sig*> signatures;
    for (auto& entry : create->second) signatures.push_back(&entry.signature);
    std::set<uint32_t> addresses;
    for (auto& group : img.Find(signatures)) addresses.insert(group.begin(), group.end());
    if (addresses.size() != 1) return true;

    // The names stay known, so the image lists 0 for what the reviewed bodies do not provide.
    std::set<std::string> dropped;
    for (auto* rows : {&sf.symbols, &sf.anchors})
        for (auto& [name, row] : *rows)
            if (row.sec == kSection) {
                row = Sig{};
                dropped.insert(name);
            }
    for (auto& name : dropped) variants.erase(name);
    for (auto& [name, row] : sf.data)
        if (dropped.count(row.in)) row = DataRef{};
    for (auto& [name, row] : link.symbols) sf.symbols[name] = row;
    for (auto& [name, row] : link.anchors) sf.anchors[name] = row;
    for (auto& [name, row] : link.data) sf.data[name] = row;
    sf.names.insert(link.names.begin(), link.names.end());
    for (auto& [name, rows] : bodies) variants[name] = std::move(rows);
    std::fprintf(stderr, "  using %s for D3D8LTCG\n", folder.string().c_str());
    used = true;
    return true;
}

int Scan(const fs::path& xbe_path, const fs::path& xdk, const fs::path& out, const std::string& name, const fs::path& command_census) {
    Image img;
    if (!img.Load(xbe_path)) return 1;
    auto& x = img.x;
    PrintLibraries(xbe_path, x);

    uint16_t build = 0;
    fs::path dir = SignatureDir(x, xdk, build);
    if (dir.empty()) return 1;
    SigFile sf;
    if (!LoadSigs(dir / "signatures.toml", sf)) return 1;
    std::fprintf(stderr, "  using %s\n", dir.string().c_str());

    auto sections = GuessCode(x);
    img.Sweep(sections);
    AbiVariants variants;
    bool link_time = false;
    if (!ReadAbiVariants(dir / "abi-variants.toml", sf, variants) ||
        !UseLinkTimeLibrary(img, dir, sf, variants, link_time)) return 1;
    AlignThreadLocalWords(img, sf);
    std::vector<std::string> report;
    std::map<std::string, uint32_t> found = FindByBytes(img, sf, report);
    std::map<std::string, uint32_t> symbols = NameSymbols(img, sf, found, report);

    // Reviewed complete bodies and callees establish library identity before
    // shared constants can claim the same start as an unrelated API.
    std::set<std::string> loose = Loose(symbols, found);  // found, but not by their bytes
    FindAbiVariantSymbols(img, variants, symbols, loose, report);

    // functions the bytes did not find: the unclaimed start whose constants are closest
    std::map<uint32_t, uint32_t> claimed = Claimed(sf, found, symbols);
    std::vector<uint32_t> bounds = Bounds(img, symbols);
    for (auto& [k, va] : FindByConstants(img, sf, symbols, bounds, claimed, report)) {
        symbols[k] = va;
        loose.insert(k);
    }
    std::map<std::string, uint32_t> data = ResolveData(img, sf, found, loose, report);
    FindStreamReferenceMethods(img,sf,data,found,symbols,loose,report);
    bounds = Bounds(img, symbols);
    std::map<std::string, std::string> abi = CheckConventions(img, bounds, sf, symbols, loose, variants, report);
    if(!FindXppGamepadType(img,sf,found,loose,data,report)) {
        PrintScan(x,symbols,data,report);return 1;
    }
    if (!ResolveAbiVariantData(img, bounds, variants, symbols, data, report)) {
        PrintScan(x, symbols, data, report);
        return 1;
    }
    FindInlineConstantWriter(img,dir,data,found,loose,symbols,report);
    FindVertexAttributeWriters(img,data,found,loose,symbols,report);
    FindResourceDataAcquire(img,data,found,loose,symbols,report);
    FindDeviceBusyQuery(img,data,symbols,report);
    FindCrtCaseCompare(img,symbols,data,report);
    if(!WriteConstantHeaderCensus(img,command_census)){std::fprintf(stderr,"cannot write command census\n");return 1;}
    PrintScan(x, symbols, data, report);

    std::string s = XbeTable(xbe_path, x, build, link_time, name, Partitions(img), sections);
    s += "\n# extra entry points\n[functions]\n";
    s += "\n# functions the host replaces or calls by name, 0 where the image has none\n[symbols]\n" + Table(symbols);
    s += "\n[data]\n" + Table(data);
    s += AbiTable(abi);
    if (out.empty()) std::fwrite(s.data(), 1, s.size(), stdout);
    else std::ofstream(out, std::ios::binary) << s;
    return 0;
}

#include "xbe_pair.inc"

}  // namespace

// Command line

int main(int argc, char** argv) {
    std::vector<std::string> a(argv + 1, argv + argc);
    auto opt = [&](const char* k) {
        auto it = std::find(a.begin(), a.end(), k);
        if (it == a.end() || it + 1 == a.end()) return std::string();
        std::string v = *(it + 1);
        a.erase(it, it + 2);
        return v;
    };
    std::string out = opt("--out");
    std::string name = opt("--name");
    std::string skip = opt("--skip");
    std::string command_census = opt("--command-census");
    std::string names = opt("--names");
    std::string top = opt("--top");
    std::string sign_config = opt("--sign-config");
    auto diff = std::find(a.begin(), a.end(), std::string("--diff"));
    bool show_diff = diff != a.end();
    if (show_diff) a.erase(diff);
    if (!a.empty() && a[0] == "--pair" && a.size() == 5) {
        size_t n = 3;
        if (!top.empty()) {
            char* end = nullptr;
            n = std::strtoul(top.c_str(), &end, 10);
            if (*end || n < 1 || n > 20) {
                std::fprintf(stderr, "--top takes 1 to 20\n");
                return 1;
            }
        }
        return Pair(std::vector<std::string>(a.begin() + 1, a.end()), names, n, show_diff, sign_config);
    }
    if (!a.empty() && a[0] == "--sign" && a.size() >= 2 && !out.empty()) {
        std::set<std::string> sk;
        for (size_t p = 0; !skip.empty() && p != std::string::npos;) {
            size_t q = skip.find(',', p);
            sk.insert(skip.substr(p, q == std::string::npos ? q : q - p));
            p = q == std::string::npos ? q : q + 1;
        }
        return Sign(out, std::vector<fs::path>(a.begin() + 1, a.end()), sk);
    }
    if (a.size() != 2) {
        std::fprintf(stderr,
                     "usage: xbe_symbols <game.xbe> <sdk>/xdk [--out config/game.toml] [--name game] [--command-census report.json]\n"
                     "       xbe_symbols --sign <config.toml>... --out signatures.toml [--skip name,...]\n"
                     "       xbe_symbols --pair <reference.xbe> <reference game.toml> <target.xbe> <target game.toml>\n"
                     "                   [--names a,b] [--top n] [--diff] [--sign-config signing.toml]\n");
        return 1;
    }
    return Scan(a[0], a[1], out, name.empty() ? "game" : name, command_census);
}
