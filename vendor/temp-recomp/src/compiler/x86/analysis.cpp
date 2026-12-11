// SPDX-License-Identifier: MIT
// From the project's modified XboxXBERecomp recompiler. See LICENSE.

#include "analysis.h"
#include "jump_buffer_saver.h"
#include "seh3_prologue.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <tuple>

Analysis::Analysis(const xbe::Image& image, const Config& config) : img(image), cfg(config) {
    ZydisDecoderInit(&dec_, ZYDIS_MACHINE_MODE_LEGACY_32, ZYDIS_STACK_WIDTH_32);
    auto is_code = [&](const xbe::Section& s) {
        for (auto& n : cfg.code_sections)
            if (s.name == n) return true;
        for (auto& p : cfg.code_prefixes)
            if (s.name.rfind(p, 0) == 0) return true;
        return false;
    };
    lo_ = 0xFFFFFFFF;
    for (auto& s : img.sections)
        if (is_code(s)) {
            lo_ = std::min(lo_, s.va);
            hi_ = std::max(hi_, s.va + s.rsize);
        }
    code_.assign(hi_ - lo_, 0);
    cover_.assign(hi_ - lo_, 0);
    for (auto& s : img.sections)
        if (is_code(s))
            for (uint32_t i = 0; i < s.rsize; i++) code_[s.va - lo_ + i] = 1;
    for (auto& r : cfg.data_ranges)
        for (uint32_t a = r.first; a < r.second; a++)
            if (a >= lo_ && a < hi_) cover_[a - lo_] = 3;
}

const uint8_t* Analysis::Bytes(uint32_t va, uint32_t& avail) const {
    int64_t o = img.Offset(va);
    if (o < 0) return nullptr;
    const xbe::Section* s = img.SectionAt(va);
    uint32_t end = s ? s->va + s->rsize : va;
    avail = end > va ? end - va : 0;
    return img.file.data() + o;
}

bool Analysis::Decode(uint32_t va, ZydisDecodedInstruction& insn, ZydisDecodedOperand* ops) const {
    uint32_t avail = 0;
    const uint8_t* p = Bytes(va, avail);
    if (!p || !avail) return false;
    return ZYAN_SUCCESS(ZydisDecoderDecodeFull(&dec_, p, std::min<uint32_t>(avail, 15), &insn, ops));
}

bool Analysis::ReadTable(uint32_t jmp_va, const ZydisDecodedOperand& mem, JumpTable& jt) {
    jt.insn = jmp_va;
    jt.table = uint32_t(mem.mem.disp.value);
    for (uint32_t i = 0; i < 1024; i++) {
        uint32_t t;
        if (!img.Read32(jt.table + i * 4, t)) break;
        if (!IsCode(t)) {
            if (i == 0 && jt.table == uint32_t(mem.mem.disp.value)) {
                // index 0 unused, its slot overlaps code: the table proper starts one entry later
                jt.table += 4;
                i = uint32_t(-1);
                continue;
            }
            break;
        }
        if (i && jt.table + i * 4 >= lo_ && jt.table + i * 4 < hi_ && cover_[jt.table + i * 4 - lo_] == 1) break;
        jt.targets.push_back(t);
        jt.slots.push_back(jt.table + i * 4);
    }
    // "neg idx; jmp [idx*4 + table]" indexes a table that ends at its base
    uint32_t avail = 0;
    const uint8_t* p = Bytes(jmp_va - 2, avail);
    bool neg = p && avail >= 2 && p[0] == 0xF7 && (p[1] & 0xF8) == 0xD8 && ZYDIS_REGISTER_EAX + (p[1] & 7) == mem.mem.index;
    if (neg || jt.targets.empty()) {
        for (uint32_t i = 1; i < 64; i++) {
            uint32_t t;
            if (!img.Read32(uint32_t(mem.mem.disp.value) - i * 4, t) || !IsCode(t) || (t > jmp_va ? t - jmp_va : jmp_va - t) > 0x1000) break;
            jt.targets.push_back(t);
            jt.slots.push_back(uint32_t(mem.mem.disp.value) - i * 4);
        }
    }
    return !jt.targets.empty();
}

static bool IsCond(ZydisMnemonic m) {
    switch (m) {
        case ZYDIS_MNEMONIC_JB: case ZYDIS_MNEMONIC_JBE: case ZYDIS_MNEMONIC_JL: case ZYDIS_MNEMONIC_JLE:
        case ZYDIS_MNEMONIC_JNB: case ZYDIS_MNEMONIC_JNBE: case ZYDIS_MNEMONIC_JNL: case ZYDIS_MNEMONIC_JNLE:
        case ZYDIS_MNEMONIC_JNO: case ZYDIS_MNEMONIC_JNP: case ZYDIS_MNEMONIC_JNS: case ZYDIS_MNEMONIC_JNZ:
        case ZYDIS_MNEMONIC_JO: case ZYDIS_MNEMONIC_JP: case ZYDIS_MNEMONIC_JS: case ZYDIS_MNEMONIC_JZ:
        case ZYDIS_MNEMONIC_JCXZ: case ZYDIS_MNEMONIC_JECXZ: case ZYDIS_MNEMONIC_LOOP:
        case ZYDIS_MNEMONIC_LOOPE: case ZYDIS_MNEMONIC_LOOPNE:
            return true;
        default:
            return false;
    }
}

bool Analysis::DecodeFlow(uint32_t va, Insn& out, JumpTable* jt) {
    ZydisDecodedInstruction in;
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    if (!Decode(va, in, ops)) return false;
    out.len = in.length;
    out.flow = Flow::Normal;
    out.target = 0;
    auto m = in.mnemonic;
    if (m == ZYDIS_MNEMONIC_CALL) {
        if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
            out.flow = Flow::Call;
            out.target = uint32_t(va + in.length + ops[0].imm.value.s);
        } else {
            out.flow = Flow::CallIndirect;
        }
    } else if (m == ZYDIS_MNEMONIC_JMP) {
        if (ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
            out.flow = Flow::Jmp;
            out.target = uint32_t(va + in.length + ops[0].imm.value.s);
        } else {
            out.flow = Flow::JmpIndirect;
            if (jt && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY && ops[0].mem.base == ZYDIS_REGISTER_NONE &&
                ops[0].mem.index != ZYDIS_REGISTER_NONE && ops[0].mem.scale == 4 && ops[0].mem.disp.has_displacement)
                ReadTable(va, ops[0], *jt);
        }
    } else if (IsCond(m)) {
        out.flow = Flow::Jcc;
        out.target = uint32_t(va + in.length + ops[0].imm.value.s);
    } else if (m == ZYDIS_MNEMONIC_INT && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && ops[0].imm.value.u == 0x2d) {
        // The NT/Xbox debugger-service envelope returns after its INT3 marker.
        // Keep that byte independently trap-able if another branch targets it.
        uint32_t available = 0;
        const auto* bytes = Bytes(va, available);
        out.flow = Flow::Stop;
        if (bytes && available > in.length && bytes[in.length] == 0xcc) {
            out.flow = Flow::Jmp;
            out.target = va + in.length + 1;
        }
    } else if (m == ZYDIS_MNEMONIC_RET) {
        out.flow = Flow::Ret;
    } else if (m == ZYDIS_MNEMONIC_IRETD || m == ZYDIS_MNEMONIC_IRET || m == ZYDIS_MNEMONIC_INT3 ||
               m == ZYDIS_MNEMONIC_HLT || m == ZYDIS_MNEMONIC_UD2 || m == ZYDIS_MNEMONIC_UD0 ||
               m == ZYDIS_MNEMONIC_UD1 || m == ZYDIS_MNEMONIC_INTO || m == ZYDIS_MNEMONIC_BOUND) {
        out.flow = Flow::Stop;
    } else if (in.meta.category == ZYDIS_CATEGORY_RET) {
        out.flow = Flow::Stop;  // far returns
    } else if (m == ZYDIS_MNEMONIC_JMP || in.meta.category == ZYDIS_CATEGORY_UNCOND_BR) {
        out.flow = Flow::Stop;  // far jumps
    }
    return true;
}

// "and r, mask; neg r; add r, end; jmp r": a jump back into a run of one byte instructions ending at end, as the
// MSVC memcpy tail copies its last dwords with a sled of movsd
bool Analysis::SledTable(uint32_t jmp_va, const uint32_t* ring, int nring, JumpTable& jt) {
    ZydisDecodedInstruction in;
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    if (!Decode(jmp_va, in, ops) || ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER) return false;
    ZydisRegister r = ops[0].reg.value;
    // add right before the jump, then neg and and further back past instructions that leave r alone
    const ZydisMnemonic want[3] = {ZYDIS_MNEMONIC_ADD, ZYDIS_MNEMONIC_NEG, ZYDIS_MNEMONIC_AND};
    uint32_t imm[3] = {};
    int k = 0;
    for (int back = 2; back <= std::min(nring, 8) && k < 3; back++) {
        if (!Decode(ring[(nring - back) & 7], in, ops)) return false;
        bool writes_r = ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                        ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, ops[0].reg.value) == r;
        if (in.mnemonic == want[k] && writes_r && (k == 1 || ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE)) {
            imm[k] = k == 1 ? 0 : uint32_t(ops[1].imm.value.u);
            k++;
        } else if (writes_r || k == 0) {
            return false;
        }
    }
    if (k < 3) return false;
    if (imm[2] > 255) return false;
    jt.insn = jmp_va;
    for (uint32_t i = 0; i <= imm[2]; i++)
        if (IsCode(imm[0] - i)) jt.targets.push_back(imm[0] - i);
    return !jt.targets.empty();
}

// Optional compiler-only diagnostic; never changes entry admission or code.
static uint32_t DiscoveryTraceEntry() {
    static const uint32_t entry=[] {
        const char* value=std::getenv("TEMP_RECOMP_TRACE_DISCOVERY");
        if(!value)return uint32_t(0);
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,0);
        return end&&*end==0?uint32_t(parsed):0u;
    }();
    return entry;
}

bool Analysis::Walk(uint32_t entry, bool trusted, std::vector<uint32_t>* calls, bool allow_instruction_overlap) {
    auto reject=[&](uint32_t at,const char* reason){
        if(entry==DiscoveryTraceEntry())
            std::fprintf(stderr,"discovery reject %08X at %08X: %s\n",entry,at,reason);
        return false;
    };
    if(entry==DiscoveryTraceEntry())
        std::fprintf(stderr,"discovery walk %08X trusted %u\n",entry,unsigned(trusted));
    struct Pending {
        uint32_t va;
        Insn insn;
    };
    std::vector<Pending> local;
    std::unordered_map<uint32_t, uint8_t> seen;
    std::vector<JumpTable> tables;
    std::set<uint32_t> bounded_table_starts;
    // Retain a real error-tail CALL, but do not decode its embedded switch data
    // as instructions. Returning unexpectedly still reaches the emitted trap.
    auto call_before_table=[&](uint32_t boundary,const uint32_t* ring,int nring){
        if(!bounded_table_starts.count(boundary))return false;
        uint32_t end=boundary;
        for(int back=1;back<=3&&back<=nring;++back){
            const uint32_t at=ring[(nring-back)&7];
            ZydisDecodedInstruction in;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];Insn flow;
            if(!Decode(at,in,ops)||at+in.length!=end||!DecodeFlow(at,flow,nullptr))return false;
            if(flow.flow==Flow::Call&&flow.target!=at+in.length&&IsCode(flow.target))return true;
            const bool identity=in.mnemonic==ZYDIS_MNEMONIC_MOV&&
                ops[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&ops[1].type==ZYDIS_OPERAND_TYPE_REGISTER&&
                ops[0].size==32&&ops[1].size==32&&ops[0].reg.value==ops[1].reg.value;
            // LEA reg,[same reg+0] is also compiler alignment padding. A
            // narrow address/destination, index or offset changes the value.
            const bool identity_lea=in.mnemonic==ZYDIS_MNEMONIC_LEA&&
                in.operand_count_visible==2&&in.address_width==32&&
                ops[0].type==ZYDIS_OPERAND_TYPE_REGISTER&&ops[0].size==32&&
                ops[1].type==ZYDIS_OPERAND_TYPE_MEMORY&&ops[1].mem.base==ops[0].reg.value&&
                ops[1].mem.index==ZYDIS_REGISTER_NONE&&
                (!ops[1].mem.disp.has_displacement||ops[1].mem.disp.value==0);
            if(in.mnemonic!=ZYDIS_MNEMONIC_NOP&&!identity&&!identity_lea)return false;
            end=at;
        }
        return false;
    };
    std::vector<uint32_t> found_calls;
    std::vector<uint32_t> work{entry};
    uint32_t stop = 0;
    if (auto e = cfg.function_ends.find(entry); e != cfg.function_ends.end()) stop = e->second;
    auto conflict = [&](uint32_t va, uint32_t len) {
        for (uint32_t i = 0; i < len; i++) {
            uint32_t a = va + i;
            if (!IsCode(a)) return true;
            uint8_t c = cover_[a - lo_];
            if (c == 3 || (c == 1 && i) || (c == 2)) return true;
        }
        return false;
    };
    while (!work.empty()) {
        uint32_t va = work.back();
        work.pop_back();
        uint32_t ring[8] = {};
        int nring = 0;
        for (;;) {
            if (insns_.count(va) || seen.count(va)) break;
            if ((va != entry && cfg.function_ends.count(va)) || (stop && va >= stop)) break;
            if (!IsCode(va)) {
                if (trusted) break;
                return reject(va,"outside code");
            }
            if (cover_[va - lo_] != 0 && (cover_[va - lo_] == 3 || (!trusted && !allow_instruction_overlap))) {
                if (trusted) break;
                if(cover_[va-lo_]==3&&call_before_table(va,ring,nring))break;
                return reject(va,"covered instruction interior or table data");
            }
            Insn insn;
            JumpTable jt;
            if (!DecodeFlow(va, insn, &jt)) {
                if (!trusted) return reject(va,"decode failed");
                insn.len = 1;
                insn.flow = Flow::Invalid;
                local.push_back({va, insn});
                seen[va] = 1;
                break;
            }
            if (stop && va + insn.len > stop) break;
            if (conflict(va, insn.len)) {
                // real control flow wins over a guessed entry decoded across these bytes: both decodes are kept
                bool data = false;
                for (uint32_t i = 0; i < insn.len; i++) data |= !IsCode(va + i) || cover_[va + i - lo_] == 3;
                if (!trusted && (!allow_instruction_overlap || data))
                    return reject(va,"instruction overlaps existing instruction/table");
                if (data) break;
            }
            local.push_back({va, insn});
            seen[va] = 1;
            ring[nring++ & 7] = va;
            if (insn.flow == Flow::Call) {
                if (insn.target == va + insn.len) {
                    // call $+5 pushes eip only
                } else if (IsCode(insn.target)) {
                    found_calls.push_back(insn.target);
                } else if (!trusted) {
                    return reject(va,"direct call outside code");
                }
            } else if (insn.flow == Flow::Jcc) {
                if (!IsCode(insn.target) && !trusted) return reject(va,"branch outside code");
                work.push_back(insn.target);
            } else if (insn.flow == Flow::Jmp) {
                if (!IsCode(insn.target) && !trusted) return reject(va,"branch outside code");
                work.push_back(insn.target);
                break;
            } else if (insn.flow == Flow::JmpIndirect) {
                if (auto s = cfg.switches.find(va); s != cfg.switches.end()) {
                    jt = JumpTable{va, 0, s->second, {}};
                    for (uint32_t t : jt.targets) work.push_back(t);
                    tables.push_back(jt);
                } else if (jt.targets.empty() && SledTable(va, ring, nring, jt)) {
                    for (uint32_t t : jt.targets) work.push_back(t);
                    tables.push_back(jt);
                } else if (!jt.targets.empty()) {
                    // bound the table from a preceding "cmp idx, n"
                    ZydisDecodedInstruction ji;
                    ZydisDecodedOperand jo[ZYDIS_MAX_OPERAND_COUNT];
                    Decode(va, ji, jo);
                    ZydisRegister idx = jo[0].mem.index;
                    uint32_t bound = 0;
                    uint32_t byte_table = 0;
                    ZydisRegister byte_idx = ZYDIS_REGISTER_NONE;
                    bool above = false;  // an unsigned range check follows the cmp
                    // A bound compared from a register the code set just before: mov r, n or push n / pop r.
                    const auto constant_in = [&](int from, ZydisRegister reg, uint32_t& value) {
                        const auto largest = [](ZydisRegister r) {
                            return ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, r);
                        };
                        for (int m = from; m < 8 && m < nring; m++) {
                            ZydisDecodedInstruction qi;
                            ZydisDecodedOperand qo[ZYDIS_MAX_OPERAND_COUNT];
                            if (!Decode(ring[(nring - 1 - m) & 7], qi, qo)) return false;
                            bool writes = false;
                            for (int i = 0; i < qi.operand_count_visible; i++)
                                writes |= qo[i].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                                          (qo[i].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) && largest(qo[i].reg.value) == reg;
                            if (!writes) continue;
                            if (qi.mnemonic == ZYDIS_MNEMONIC_MOV && qo[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE &&
                                qo[0].size == 32) {
                                value = uint32_t(qo[1].imm.value.u);
                                return true;
                            }
                            if (qi.mnemonic != ZYDIS_MNEMONIC_POP) return false;
                            for (int p = m + 1; p < 8 && p < nring; p++) {
                                if (!Decode(ring[(nring - 1 - p) & 7], qi, qo)) return false;
                                if (qi.mnemonic == ZYDIS_MNEMONIC_PUSH && qo[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                                    value = uint32_t(qo[0].imm.value.u);
                                    return true;
                                }
                                for (int i = 0; i < qi.operand_count; i++)  // nothing between may move the stack
                                    if ((qo[i].type == ZYDIS_OPERAND_TYPE_REGISTER && largest(qo[i].reg.value) == ZYDIS_REGISTER_ESP) ||
                                        (qo[i].type == ZYDIS_OPERAND_TYPE_MEMORY && qo[i].mem.base == ZYDIS_REGISTER_ESP))
                                        return false;
                            }
                            return false;
                        }
                        return false;
                    };
                    for (int k = 1; k < 8 && k < nring; k++) {
                        uint32_t pa = ring[(nring - 1 - k) & 7];
                        ZydisDecodedInstruction pi;
                        ZydisDecodedOperand po[ZYDIS_MAX_OPERAND_COUNT];
                        if (!Decode(pa, pi, po)) break;
                        if (pi.mnemonic == ZYDIS_MNEMONIC_MOVZX && po[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                            ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, po[0].reg.value) == idx &&
                            po[1].type == ZYDIS_OPERAND_TYPE_MEMORY && po[1].size == 8 &&
                            po[1].mem.base != ZYDIS_REGISTER_NONE && po[1].mem.disp.has_displacement) {
                            byte_table = uint32_t(po[1].mem.disp.value);
                            byte_idx = po[1].mem.base;
                            continue;
                        }
                        above |= pi.mnemonic == ZYDIS_MNEMONIC_JNBE || pi.mnemonic == ZYDIS_MNEMONIC_JNB;
                        // Further back the compiler has moved other work between the cmp and the jump. The index must
                        // still be the compared one.
                        if (k >= 3) {
                            const ZydisRegister used = byte_idx != ZYDIS_REGISTER_NONE ? byte_idx : idx;
                            bool written = pi.meta.category == ZYDIS_CATEGORY_CALL || (k > 3 && !above);
                            for (int i = 0; i < pi.operand_count_visible; i++)
                                written |= po[i].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                                           (po[i].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) &&
                                           ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, po[i].reg.value) == used;
                            if (written) break;
                        }
                        uint32_t compared = 0;
                        if (pi.mnemonic == ZYDIS_MNEMONIC_CMP && po[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                            (po[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE ||
                             (po[1].type == ZYDIS_OPERAND_TYPE_REGISTER && po[0].size == 32 &&
                              constant_in(k + 1, ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, po[1].reg.value),
                                          compared)))) {
                            ZydisRegister r = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, po[0].reg.value);
                            if (po[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) compared = uint32_t(po[1].imm.value.u);
                            if (r == idx || r == byte_idx) bound = compared + 1;
                            // An index that cannot be 0 addresses its byte table from before the table's start.
                            for (uint32_t i = 0; k > 3 && byte_table && i < bound && i < 4096; i++) {
                                const uint32_t a = byte_table + i;
                                if (IsCode(a) && (cover_[a - lo_] == 1 || cover_[a - lo_] == 2 || seen.count(a) ||
                                                  a == uint32_t(jo[0].mem.disp.value))) bound = 0;
                            }
                            break;
                        }
                    }
                    if (bound && bound < 4096) {
                        uint32_t n = bound;
                        if (byte_table) {
                            uint32_t mx = 0;
                            for (uint32_t i = 0; i < bound; i++) {
                                int64_t o = img.Offset(byte_table + i);
                                if (o >= 0) mx = std::max<uint32_t>(mx, img.file[size_t(o)]);
                                if (byte_table + i >= lo_ && byte_table + i < hi_) cover_[byte_table + i - lo_] = 3;
                            }
                            n = mx + 1;
                        }
                        jt.targets.clear();
                        jt.slots.clear();
                        uint32_t base = uint32_t(ji.operand_count ? jo[0].mem.disp.value : jt.table);
                        for (uint32_t i = 0; i < n; i++) {
                            uint32_t t;
                            if (!img.Read32(base + i * 4, t)) break;
                            jt.targets.push_back(t);
                            jt.slots.push_back(base + i * 4);
                        }
                        if(jt.targets.size()==n&&!jt.slots.empty()&&
                           std::all_of(jt.targets.begin(),jt.targets.end(),[&](uint32_t target){return IsCode(target);}))
                            bounded_table_starts.insert(jt.slots.front());
                    }
                    if (!bound && byte_table) {
                        // unbounded index table: it runs while its bytes index the dword table
                        for (uint32_t a = byte_table; a >= lo_ && a < hi_ && a - byte_table < 4096 && cover_[a - lo_] == 0; a++) {
                            int64_t o = img.Offset(a);
                            if (o < 0 || img.file[size_t(o)] >= jt.targets.size()) break;
                            cover_[a - lo_] = 3;
                        }
                    }
                    for (uint32_t i = 0; i < jt.targets.size(); i++) {
                        uint32_t a = jt.slots[i];
                        if (a >= lo_ && a + 4 <= hi_)
                            for (int b = 0; b < 4; b++) cover_[a + b - lo_] = 3;
                        if (IsCode(jt.targets[i])) work.push_back(jt.targets[i]);
                    }
                    tables.push_back(jt);
                }
                break;
            } else if (insn.flow == Flow::Ret || insn.flow == Flow::Stop) {
                break;
            }
            va += insn.len;
            if (functions.count(va) && va != entry) break;  // fall into the next function
        }
    }
    for (auto& p : local) {
        insns_[p.va] = p.insn;
        if (p.va >= lo_ && p.va < hi_) {
            cover_[p.va - lo_] = 1;
            for (uint32_t i = 1; i < p.insn.len && p.va + i < hi_; i++) cover_[p.va + i - lo_] = 2;
        }
    }
    for (auto& t : tables) jump_tables[t.insn] = t;
    if (calls) calls->insert(calls->end(), found_calls.begin(), found_calls.end());
    return true;
}

// an untrusted entry must follow padding, a return or an unconditional jump
bool Analysis::PlausibleEntry(uint32_t va) const {
    const xbe::Section* sec = img.SectionAt(va);
    if (sec && sec->va == va) return true;
    auto byte = [&](uint32_t a) -> int {
        int64_t o = img.Offset(a);
        return o < 0 ? -1 : img.file[size_t(o)];
    };
    if (va >= lo_ && va < hi_ && cover_[va - lo_] == 1) {
        // inside decoded code: only right after a jmp, ret or padding
        int pb = byte(va - 1);
        if ((pb == 0xCC || pb == 0x90) && va > lo_ && cover_[va - 1 - lo_] == 0) return true;
        for (uint32_t n = 1; n <= 15 && va >= lo_ + n; n++) {
            auto it = insns_.find(va - n);
            if (it == insns_.end() || it->second.len != n) continue;
            Flow f = it->second.flow;
            if (f == Flow::Jmp || f == Flow::JmpIndirect || f == Flow::Ret || f == Flow::Stop) return true;
            int b = byte(va - n);
            return b == 0xCC || b == 0x90;
        }
        return false;
    }
    if (va > lo_ && cover_[va - 1 - lo_] == 3) return true;  // right after a jump table
    int p1 = byte(va - 1);
    if (p1 == 0xCC || p1 == 0x90 || p1 == 0xC3) return true;  // int3 or nop padding, ret
    if (byte(va - 3) == 0xC2 && byte(va - 1) == 0) return true;  // ret n, n below 256
    if (va >= lo_ + 5 && byte(va - 5) == 0xE9 && cover_[va - 5 - lo_] == 1) return true;  // jmp rel32
    if (va >= lo_ + 2 && byte(va - 2) == 0xEB && cover_[va - 2 - lo_] == 1) return true;  // jmp rel8
    if (byte(va - 6) == 0xFF && byte(va - 5) == 0x25) return true;  // jmp [import]
    if (byte(va - 2) == 0xFF && (byte(va - 1) & 0xF8) == 0xE0) return true;  // jmp reg
    for (uint32_t n = 1; n <= 15 && va >= lo_ + n; n++) {
        auto it = insns_.find(va - n);
        if (it == insns_.end() || it->second.len != n) continue;
        Flow f = it->second.flow;
        if (f == Flow::Jmp || f == Flow::JmpIndirect || f == Flow::Ret) return true;
    }
    // alignment filler that starts where an entry could
    for (uint32_t n = 2; n < 16 && !(va & 15) && va >= lo_ + n; n++)
        if (cover_[va - n - lo_] == 0 && FillerEnd(va - n) == va && PlausibleEntry(va - n)) return true;
    return false;
}

// An undecoded va that PlausibleEntry accepts because the byte before it is a return (0xC3) or padding (0x90,
// 0xCC) may sit inside an instruction that merely contains that byte (add ebx, imm32 is 81 C3 imm32; Madden NFL
// 06's call at 2D002B has a 90 in its rel32, and a .rdata word 002D002D made a false entry there that hid the
// function at 2CFF00). Decode forward from the closest earlier 16-byte boundary that follows padding or is a known
// entry: true only when that decode shows the byte inside a longer instruction that is no nop (66 90 is padding).
// Without such a boundary, or where the decode meets a jump table or fails, the guess stands.
bool Analysis::PaddingByteInsideInstruction(uint32_t va) const {
    auto byte = [&](uint32_t a) -> int {
        int64_t o = img.Offset(a);
        return o < 0 ? -1 : img.file[size_t(o)];
    };
    if (va < lo_ + 2 || va > hi_ || cover_[va - 1 - lo_] != 0) return false;
    if (const int before = byte(va - 1); before != 0xC3 && before != 0x90 && before != 0xCC) return false;
    for (uint32_t a = (va - 1) & ~15u; a > lo_ && va - a <= 4096; a -= 16) {
        const int pb = byte(a - 1);
        if (!functions.count(a) && pb != 0xCC && pb != 0x90) continue;
        if (cover_[a - lo_] != 0 && !insns_.count(a)) continue;
        for (uint32_t at = a; at < va;) {
            if (cover_[at - lo_] == 3) return false;
            uint32_t len;
            if (auto it = insns_.find(at); it != insns_.end()) {
                len = it->second.len;
            } else {
                ZydisDecodedInstruction in;
                ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
                if (!Decode(at, in, ops)) return false;
                len = in.length;
            }
            if (at + len > va - 1) {
                if (at == va - 1 && len == 1) return false;
                ZydisDecodedInstruction in;
                ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
                return !Decode(at, in, ops) || in.mnemonic != ZYDIS_MNEMONIC_NOP;
            }
            at += len;
        }
        return false;
    }
    return false;
}

// The 16-byte boundary reached from va by the instructions assemblers align code with, or 0. They change nothing:
// nop, mov reg, reg, lea reg, [reg+0], and short jumps to the boundary.
uint32_t Analysis::FillerEnd(uint32_t va) const {
    const uint32_t end = (va + 15) & ~15u;
    for (uint32_t at = va; at < end;) {
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!Decode(at, in, ops) || in.length > end - at) return 0;
        const auto& to = ops[0];
        const auto& from = ops[1];
        if (in.mnemonic == ZYDIS_MNEMONIC_JMP) {
            if (in.length != 2 || to.type != ZYDIS_OPERAND_TYPE_IMMEDIATE ||
                at + in.length + uint32_t(to.imm.value.s) != end) return 0;
        } else if (in.mnemonic == ZYDIS_MNEMONIC_MOV || in.mnemonic == ZYDIS_MNEMONIC_LEA) {
            if (to.type != ZYDIS_OPERAND_TYPE_REGISTER || to.size != 32) return 0;
            if (in.mnemonic == ZYDIS_MNEMONIC_MOV
                    ? from.type != ZYDIS_OPERAND_TYPE_REGISTER || from.reg.value != to.reg.value
                    : from.mem.base != to.reg.value || from.mem.index != ZYDIS_REGISTER_NONE || from.mem.disp.value != 0)
                return 0;
        } else if (in.mnemonic != ZYDIS_MNEMONIC_NOP) {
            return 0;
        }
        at += in.length;
    }
    return end > va ? end : 0;
}

// MSVC adapts a stack callback to a member function by loading its first
// argument into ECX and tail-jumping to the actual method. A decoded code
// pointer can establish this entry even if speculative discovery decoded
// instructions across its callee. Keep verified jump-table bytes protected.
bool Analysis::IsStackCallbackAdapter(uint32_t va) {
    ZydisDecodedInstruction in;
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    if (!PlausibleEntry(va) || !Decode(va, in, ops) || in.mnemonic != ZYDIS_MNEMONIC_MOV ||
        in.operand_count_visible != 2 || in.address_width != 32 ||
        ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER || ops[0].reg.value != ZYDIS_REGISTER_ECX ||
        ops[1].type != ZYDIS_OPERAND_TYPE_MEMORY || ops[1].size != 32 ||
        ops[1].mem.base != ZYDIS_REGISTER_ESP || ops[1].mem.index != ZYDIS_REGISTER_NONE ||
        !ops[1].mem.disp.has_displacement || ops[1].mem.disp.value != 4)
        return false;
    Insn tail;
    return DecodeFlow(va + in.length, tail, nullptr) && tail.flow == Flow::Jmp &&
           tail.target != va && IsCode(tail.target) && PlausibleEntry(tail.target);
}

void Analysis::Adopt(const std::vector<uint32_t>& calls, bool trusted) {
    std::deque<std::pair<uint32_t, bool>> q;
    for (uint32_t c : calls) q.push_back({c, trusted});
    while (!q.empty()) {
        auto [f, tr] = q.front();
        q.pop_front();
        if (functions.count(f)) continue;
        if (!IsCode(f)) continue;
        uint8_t cov = cover_[f - lo_];
        if (cov == 2 || cov == 3) continue;  // lands inside an instruction or data
        std::vector<uint32_t> more;
        if (cov == 1) {
            functions.insert(f);
            continue;
        }
        if (!Walk(f, tr, &more)) continue;
        functions.insert(f);
        for (uint32_t m : more) q.push_back({m, tr});
    }
}

void Analysis::SeedPointers(bool late) {
    std::vector<uint32_t> cands;
    std::set<uint32_t> vtable;  // runs of code pointers, entries even without padding before them
    for (auto& s : img.sections) {
        bool code = false;
        for (auto& n : cfg.code_sections) code |= s.name == n;
        for (auto& p : cfg.code_prefixes) code |= s.name.rfind(p, 0) == 0;
        uint32_t start = s.raw, end = s.raw + s.rsize;
        for (uint32_t o = start; o + 4 <= end; o += (code ? 1 : 4)) {
            uint32_t v = img.U32(o);
            if (!IsCode(v)) continue;
            if (code) continue;  // pointers inside code sections come only from jump tables
            cands.push_back(v);
            if ((o >= start + 4 && IsCode(img.U32(o - 4))) || (o + 8 <= end && IsCode(img.U32(o + 4)))) vtable.insert(v);
        }
    }
    std::sort(cands.begin(), cands.end());
    cands.erase(std::unique(cands.begin(), cands.end()), cands.end());
    size_t added = 0, rejected = 0;
    // late: seeds rejected before the code above them was decoded, then decoded as the tail of the function that
    // jumps to them. A conditional jump target is a label inside a function.
    std::set<uint32_t> labels;
    if (late)
        for (auto& [va, insn] : insns_)
            if (insn.flow == Flow::Jcc) labels.insert(insn.target);
    for (uint32_t c : cands) {
        if (functions.count(c)) continue;
        uint8_t cov = cover_[c - lo_];
        if(c==DiscoveryTraceEntry())std::fprintf(stderr,"discovery pointer %08X late %u coverage %u plausible %u vtable %u\n",c,unsigned(late),unsigned(cov),unsigned(PlausibleEntry(c)),unsigned(vtable.count(c)!=0));
        if (late) {
            if (cov == 1 && PlausibleEntry(c) && !labels.count(c)) {
                functions.insert(c);
                added++;
            }
            continue;
        }
        bool vt = vtable.count(c) != 0;
        if (cov == 1) {
            if (PlausibleEntry(c) || (vt && insns_.count(c))) {
                functions.insert(c);
                added++;
            } else {
                rejected++;
            }
            continue;
        }
        if (cov != 0 || !PlausibleEntry(c) || PaddingByteInsideInstruction(c)) {
            rejected++;
            continue;
        }
        std::vector<uint32_t> calls;
        if (Walk(c, false, &calls)) {
            functions.insert(c);
            added++;
            Adopt(calls, false);
            // A word that points at nop filler before a 16-byte boundary is most likely a constant: the
            // walk from it makes the function after the filler its tail, so that function, whose own
            // address may only sit in a code section's table, would have no entry (MechAssault demo:
            // a .rdata word 1E92D4 hid a render state setter at 1E92E0). It gets one here too.
            const int64_t at = img.Offset(c);
            if (at >= 0 && img.file[size_t(at)] == 0x90)
                if (const uint32_t after = FillerEnd(c); after && !functions.count(after) && insns_.count(after))
                    functions.insert(after);
        } else {
            rejected++;
        }
    }
    if (late) std::fprintf(stderr, "late pointer seeds: %zu\n", added);
    else std::fprintf(stderr, "pointer seeds: %zu accepted, %zu rejected\n", added, rejected);
}

void Analysis::GapFill() {
    size_t added = 0;
    for (uint32_t va = lo_; va < hi_;) {
        if (!code_[va - lo_] || cover_[va - lo_] != 0) {
            va++;
            continue;
        }
        int64_t o = img.Offset(va);
        uint8_t b = o >= 0 ? img.file[size_t(o)] : 0;
        if (const uint32_t filler = FillerEnd(va)) {
            va = filler;
            continue;
        }
        if (b == 0xCC || b == 0x90 || b == 0x00 || !PlausibleEntry(va)) {
            va++;
            continue;
        }
        std::vector<uint32_t> calls;
        if (Walk(va, false, &calls)) {
            functions.insert(va);
            speculative_gap_entries.insert(va);
            added++;
            Adopt(calls, false);
        } else {
            va++;
        }
    }
    std::fprintf(stderr, "gap fill: %zu functions\n", added);
}

void Analysis::Run() {
    std::deque<uint32_t> q;
    q.push_back(img.entry);
    for (auto& f : cfg.functions) q.push_back(f.first);
    auto drain = [&] {
        while (!q.empty()) {
            uint32_t f = q.front();
            q.pop_front();
            if (functions.count(f) || !IsCode(f)) continue;
            functions.insert(f);
            std::vector<uint32_t> calls;
            Walk(f, true, &calls);
            q.insert(q.end(), calls.begin(), calls.end());
        }
    };
    drain();
    std::fprintf(stderr, "direct: %zu functions, %zu instructions\n", functions.size(), insns_.size());
    if (cfg.pointer_seeds) SeedPointers();
    if (cfg.gap_fill) GapFill();
    // immediates that point at code are callbacks: make sure they are entries
    size_t imm = 0;
    std::vector<uint32_t> extra;
    for (auto& [va, insn] : insns_) {
        if (insn.flow != Flow::Normal) continue;
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!Decode(va, in, ops)) continue;
        if (in.mnemonic != ZYDIS_MNEMONIC_PUSH && in.mnemonic != ZYDIS_MNEMONIC_MOV) continue;
        for (int i = 0; i < in.operand_count_visible; i++)
            if (ops[i].type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
                uint32_t v = uint32_t(ops[i].imm.value.u);
                // A stored callback can enter an already decoded suffix without
                // padding or a preceding return. Instruction boundaries are
                // established here; undecoded guesses still need the entry gate.
                if (IsCode(v) && !functions.count(v) &&
                    (insns_.count(v) || PlausibleEntry(v))) extra.push_back(v);
            }
    }
    std::sort(extra.begin(), extra.end());
    extra.erase(std::unique(extra.begin(), extra.end()), extra.end());
    for (uint32_t v : extra) {
        if (functions.count(v)) continue;
        uint8_t cov = cover_[v - lo_];
        if (cov == 1) {
            functions.insert(v);
            imm++;
        } else if (cov == 0) {
            std::vector<uint32_t> calls;
            if (Walk(v, false, &calls) ||
                (IsStackCallbackAdapter(v) && Walk(v, false, &calls, true))) {
                functions.insert(v);
                imm++;
                Adopt(calls, false);
            }
        }
    }
    EhContinuations();
    Seh3Continuations();
    NonlocalContinuations();
    // every direct call from decoded code names a function
    for (bool changed = true; changed;) {
        changed = false;
        std::vector<uint32_t> targets;
        for (auto& [va, insn] : insns_)
            if (insn.flow == Flow::Call && IsCode(insn.target) && !functions.count(insn.target)) targets.push_back(insn.target);
        for (uint32_t t : targets) {
            if (functions.count(t)) continue;
            uint8_t cov = cover_[t - lo_];
            if (cov == 2 || cov == 3) continue;
            std::vector<uint32_t> calls;
            if (cov == 0) Walk(t, true, &calls);
            functions.insert(t);
            changed = true;
        }
    }
    if (cfg.pointer_seeds) SeedPointers(true);
    // Never treat a referenced or declared entry as a disposable gap guess.
    // Scan unaligned absolute words too; conservative false positives simply
    // retain the entry guard. No function or generated wrapper is removed.
    speculative_gap_entries.erase(img.entry);speculative_gap_entries.erase(cfg.entry);
    for(const auto&[at,name]:cfg.functions)speculative_gap_entries.erase(at);
    for(const auto&[name,at]:cfg.symbols)speculative_gap_entries.erase(at);
    for(const auto&[name,at]:cfg.data)speculative_gap_entries.erase(at);
    for(auto at:cfg.trace)speculative_gap_entries.erase(at);
    for(auto at:continuations)speculative_gap_entries.erase(at);
    for(const auto&[at,in]:insns_)if(in.flow==Flow::Call||in.flow==Flow::Jmp||in.flow==Flow::Jcc)speculative_gap_entries.erase(in.target);
    for(const auto&[at,table]:jump_tables)for(auto target:table.targets)speculative_gap_entries.erase(target);
    for(size_t o=0;o+4<=img.file.size()&&!speculative_gap_entries.empty();++o)speculative_gap_entries.erase(img.U32(o));
    size_t bytes = 0, overlaps = 0;
    for (auto& [va, insn] : insns_) {
        bytes += insn.len;
        for (uint32_t i = 1; i < insn.len; i++)
            if (insns_.count(va + i)) overlaps++;
    }
    std::fprintf(stderr, "overlapping decodes: %zu\n", overlaps);
    std::fprintf(stderr, "total: %zu functions, %zu instructions, %zu code bytes of %u, %zu jump tables, %zu callback entries\n",
                 functions.size(), insns_.size(), bytes, hi_ - lo_, jump_tables.size(), imm);
}

void Analysis::MakeFunction(uint32_t va) {
    if (functions.count(va) || !IsCode(va)) return;
    uint8_t cov = cover_[va - lo_];
    if (cov == 2 || cov == 3) return;
    std::vector<uint32_t> calls;
    if (cov == 0) Walk(va, true, &calls);
    functions.insert(va);
}

// A recognized saver records the return PC as data, so immediate-pointer
// discovery cannot find the later non-local destination. Preserve its original
// implementation and expose only the direct caller's instruction boundary.
void Analysis::NonlocalContinuations() {
    enum class Saver : uint8_t { None, JumpBuffer, RegisterFile, ContextSwitch };
    std::map<uint32_t,Saver> savers;
    std::vector<std::tuple<uint32_t,uint32_t,Saver>> calls;
    for(const auto&[at,insn]:insns_)if(insn.flow==Flow::Call&&IsCode(insn.target)) {
        auto[it,added]=savers.emplace(insn.target,Saver::None);
        if(added){
            uint32_t available=0;const auto*bytes=Bytes(insn.target,available);
            const uint32_t size=temp_recomp::kJumpBufferSaverBytes;
            bool valid=bytes&&available>=size&&IsCode(insn.target+size-1)&&
                temp_recomp::IsJumpBufferSaverRecord(std::span<const uint8_t>(bytes,size));
            std::set<uint32_t> boundaries,branches;
            for(uint32_t offset=0;valid&&offset<size;){
                ZydisDecodedInstruction decoded;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];Insn flow;JumpTable table;
                const auto va=insn.target+offset;boundaries.insert(va);
                if(!Decode(va,decoded,ops)||decoded.length>size-offset||!DecodeFlow(va,flow,&table)){valid=false;break;}
                if(flow.flow==Flow::Call||flow.flow==Flow::CallIndirect||flow.flow==Flow::JmpIndirect||flow.flow==Flow::Stop||flow.flow==Flow::Invalid)valid=false;
                if((flow.flow==Flow::Jmp||flow.flow==Flow::Jcc)&&
                   (flow.target<insn.target||flow.target>=insn.target+size))valid=false;
                if(flow.flow==Flow::Ret&&offset+decoded.length!=size)valid=false;
                if(flow.flow==Flow::Jmp||flow.flow==Flow::Jcc)branches.insert(flow.target);
                for(uint32_t byte=0;valid&&byte<decoded.length;++byte)if(!IsCode(va+byte))valid=false;
                offset+=decoded.length;
            }
            for(auto branch:branches)if(!boundaries.count(branch))valid=false;
            if(valid)it->second=Saver::JumpBuffer;
            else if(bytes&&available>=temp_recomp::kRegisterFileSaverBytes&&
                    IsCode(insn.target+temp_recomp::kRegisterFileSaverBytes-1)&&
                    temp_recomp::IsRegisterFileSaver(std::span<const uint8_t>(bytes,temp_recomp::kRegisterFileSaverBytes)))
                it->second=Saver::RegisterFile;
            else if(bytes&&available>=temp_recomp::kContextSwitchSaverBytes&&
                    IsCode(insn.target+temp_recomp::kContextSwitchSaverBytes-1)&&
                    temp_recomp::IsContextSwitchSaver(std::span<const uint8_t>(bytes,temp_recomp::kContextSwitchSaverBytes)))
                it->second=Saver::ContextSwitch;
        }
        if(it->second!=Saver::None&&InsnAt(at+insn.len))calls.emplace_back(at,at+insn.len,it->second);
    }
    std::vector<uint32_t> schedulers;
    for(auto[call,target,kind]:calls){
        MakeFunction(target);if(!functions.count(target))continue;
        nonlocal_calls.emplace(call,target);continuations.insert(target);
        if(kind==Saver::ContextSwitch)coroutine_points.insert(call);
        if(kind==Saver::RegisterFile)schedulers.push_back(target);
    }
    SwitchReturns();
    // A coroutine scheduler: after saving its registers it reserves stack and calls the coroutine, and elsewhere
    // returns into a stack it switched to. The instruction after that call is where a coroutine that was suspended
    // and resumed later returns to.
    for(auto continuation:schedulers){
        const auto body=Body(continuation);
        bool enters=false;std::vector<uint32_t> starts;
        for(auto va:body){
            ZydisDecodedInstruction in;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if(!Decode(va,in,ops))continue;
            if(const auto*i=InsnAt(va);i&&i->flow==Flow::Ret&&switch_rets.count(va))enters=true;
            if(in.mnemonic!=ZYDIS_MNEMONIC_SUB||ops[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||ops[0].reg.value!=ZYDIS_REGISTER_ESP||
               ops[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||ops[1].imm.value.u<0x1000)continue;
            uint32_t at=va+in.length;
            for(int step=0;step<6;++step){
                const auto*i=InsnAt(at);
                if(!i)break;
                if(i->flow==Flow::Call){if(IsCode(i->target)&&InsnAt(at+i->len))starts.push_back(at);break;}
                if(i->flow!=Flow::Normal)break;
                at+=i->len;
            }
        }
        if(!enters)continue;
        for(auto call:starts){
            const uint32_t next=call+InsnAt(call)->len;
            MakeFunction(next);if(!functions.count(next))continue;
            coroutine_starts.insert(call);continuations.insert(next);
        }
    }
    std::fprintf(stderr,"non-local jump continuations: %zu direct saver call sites;original bodies retained\n",nonlocal_calls.size());
    if(!coroutine_points.empty()||!coroutine_starts.empty()||!switch_rets.empty())
        std::fprintf(stderr,"coroutines: %zu context-switch saver calls, %zu scheduler starts, %zu returns after a stack switch\n",
                     coroutine_points.size(),coroutine_starts.size(),switch_rets.size());
}

// A return in the straight line after esp was loaded from memory goes wherever the switched stack says: a longjmp
// into saved registers, or a scheduler returning into a coroutine's stack it put back.
void Analysis::SwitchReturns() {
    for(const auto&[va,insn]:insns_){
        if(insn.flow!=Flow::Normal)continue;
        ZydisDecodedInstruction in;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if(!Decode(va,in,ops)||in.mnemonic!=ZYDIS_MNEMONIC_MOV||ops[0].type!=ZYDIS_OPERAND_TYPE_REGISTER||
           ops[0].reg.value!=ZYDIS_REGISTER_ESP||ops[1].type!=ZYDIS_OPERAND_TYPE_MEMORY)continue;
        uint32_t at=va+insn.len;
        for(int step=0;step<32;++step){
            const auto*i=InsnAt(at);
            if(!i)break;
            if(i->flow==Flow::Ret){switch_rets.insert(at);break;}
            if(i->flow!=Flow::Normal||!Decode(at,in,ops)||in.mnemonic==ZYDIS_MNEMONIC_LEAVE)break;
            bool writes_esp=false;
            for(uint32_t k=0;k<in.operand_count_visible;++k)
                if(ops[k].type==ZYDIS_OPERAND_TYPE_REGISTER&&ops[k].reg.value==ZYDIS_REGISTER_ESP&&
                   (ops[k].actions&ZYDIS_OPERAND_ACTION_MASK_WRITE)&&in.mnemonic!=ZYDIS_MNEMONIC_ADD&&in.mnemonic!=ZYDIS_MNEMONIC_SUB)
                    writes_esp=true;
            if(writes_esp)break;
            at+=i->len;
        }
    }
}

// MSVC C++ EH: a frame's handler thunk is "mov eax, FuncInfo; jmp __CxxFrameHandler". Its catch blocks and unwind
// actions are called through pointers, and a catch block returns in eax where its function resumes.
void Analysis::EhContinuations() {
    std::vector<uint32_t> thunks(functions.begin(), functions.end());
    size_t catches = 0;
    for (uint32_t f : thunks) {
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!Decode(f, in, ops) || in.mnemonic != ZYDIS_MNEMONIC_MOV || ops[0].type != ZYDIS_OPERAND_TYPE_REGISTER ||
            ops[0].reg.value != ZYDIS_REGISTER_EAX || ops[1].type != ZYDIS_OPERAND_TYPE_IMMEDIATE)
            continue;
        uint32_t info = uint32_t(ops[1].imm.value.u), magic = 0, max_state = 0, unwind = 0, tries = 0, map = 0;
        if (!Decode(f + in.length, in, ops) || in.mnemonic != ZYDIS_MNEMONIC_JMP) continue;
        // FuncInfo: magic, maxState, pUnwindMap, nTryBlocks, pTryBlockMap
        if (!img.Read32(info, magic) || magic < 0x19930520 || magic > 0x19930522) continue;
        img.Read32(info + 4, max_state);
        img.Read32(info + 8, unwind);
        img.Read32(info + 12, tries);
        img.Read32(info + 16, map);
        // unwind map entries are 8 bytes, the action at +4
        for (uint32_t i = 0; i < max_state && i < 4096; i++) {
            uint32_t action = 0;
            if (img.Read32(unwind + i * 8 + 4, action) && action) MakeFunction(action);
        }
        // try blocks are 20 bytes, nCatches at +12, handler array at +16; handlers are 16 bytes, the address at +12
        for (uint32_t t = 0; t < tries && t < 1024; t++) {
            uint32_t count = 0, handlers = 0;
            img.Read32(map + t * 20 + 12, count);
            img.Read32(map + t * 20 + 16, handlers);
            for (uint32_t h = 0; h < count && h < 64; h++) {
                uint32_t block = 0;
                if (!img.Read32(handlers + h * 16 + 12, block) || !IsCode(block)) continue;
                MakeFunction(block);
                // the block's rets are "mov eax, continuation; ret"
                std::vector<uint32_t> body = Body(block);
                for (size_t k = 1; k < body.size(); k++) {
                    const Insn* r = InsnAt(body[k]);
                    if (!r || r->flow != Flow::Ret || !Decode(body[k - 1], in, ops) || body[k - 1] + in.length != body[k]) continue;
                    if (in.mnemonic == ZYDIS_MNEMONIC_MOV && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                        ops[0].reg.value == ZYDIS_REGISTER_EAX && ops[1].type == ZYDIS_OPERAND_TYPE_IMMEDIATE &&
                        IsCode(uint32_t(ops[1].imm.value.u))) {
                        uint32_t c = uint32_t(ops[1].imm.value.u);
                        MakeFunction(c);
                        if (functions.count(c)) continuations.insert(c);
                    }
                }
                catches++;
            }
        }
    }
    std::fprintf(stderr, "c++ eh: %zu catch blocks, %zu continuations\n", catches, continuations.size());
}


// SEH3 __except blocks restore the owning frame's saved ESP and do not return
// to the dispatcher that called them. __finally blocks and filters DO return.
// Recover table bounds from the owner's literal scope-state writes, not by
// scanning into adjacent tables. There are no per-image addresses here.
void Analysis::Seh3Continuations() {
    std::vector<uint32_t> owners(functions.begin(),functions.end());
    auto exact=[&](uint32_t va,uint32_t size,auto predicate) {
        uint32_t available=0;const auto* p=Bytes(va,available);
        if(!p||available<size||!predicate(std::span<const uint8_t>(p,size)))return false;
        for(uint32_t i=0;i<size;++i)if(!IsCode(va+i))return false;
        return true;
    };
    auto entry=[&](uint32_t va) {
        return IsCode(va)&&cover_[va-lo_]!=2&&cover_[va-lo_]!=3;
    };
    for(uint32_t owner:owners) {
        ZydisDecodedInstruction in;ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        uint32_t at=owner;
        if(!Decode(at,in,ops)||in.mnemonic!=ZYDIS_MNEMONIC_PUSH||
           ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE||ops[0].imm.value.u<4||
           ops[0].imm.value.u>0x100000)continue;
        at+=in.length;
        if(!Decode(at,in,ops)||in.mnemonic!=ZYDIS_MNEMONIC_PUSH||
           ops[0].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE)continue;
        uint32_t table=uint32_t(ops[0].imm.value.u);at+=in.length;
        const auto* call=InsnAt(at);
        if((table&3)||!call||call->flow!=Flow::Call||
           !exact(call->target,temp_recomp::kSeh3Prologue.size(),temp_recomp::IsSeh3Prologue))continue;
        uint32_t dispatcher=0;
        if(!img.Read32(call->target+1,dispatcher)||
           !exact(dispatcher,temp_recomp::kSeh3Dispatcher.size(),temp_recomp::IsSeh3Dispatcher))continue;
        // Relocations must still name real direct-call code entries.
        bool valid=true;
        for(uint32_t off=0;valid&&off<temp_recomp::kSeh3Dispatcher.size();) {
            if(!Decode(dispatcher+off,in,ops)){valid=false;break;}
            if(in.mnemonic==ZYDIS_MNEMONIC_CALL&&ops[0].type==ZYDIS_OPERAND_TYPE_IMMEDIATE&&
               !entry(uint32_t(dispatcher+off+in.length+ops[0].imm.value.s)))valid=false;
            off+=in.length;
        }
        uint32_t count=0;
        for(uint32_t va:Body(owner)) {
            if(!Decode(va,in,ops)||!in.operand_count_visible)continue;
            const auto& m=ops[0];
            if(m.type!=ZYDIS_OPERAND_TYPE_MEMORY||m.mem.base!=ZYDIS_REGISTER_EBP||
               m.mem.index!=ZYDIS_REGISTER_NONE||m.mem.disp.value!=-4||
               !(m.actions&ZYDIS_OPERAND_ACTION_MASK_WRITE))continue;
            if(m.size!=32||ops[1].type!=ZYDIS_OPERAND_TYPE_IMMEDIATE){valid=false;break;}
            const uint32_t value=uint32_t(ops[1].imm.value.u);
            if(in.mnemonic==ZYDIS_MNEMONIC_MOV) {
                if(value!=UINT32_MAX) {
                    if(value>=64){valid=false;break;}
                    count=std::max(count,value+1);
                }
            } else if(in.mnemonic==ZYDIS_MNEMONIC_AND&&value==0)count=std::max(count,1u);
            else if(in.mnemonic!=ZYDIS_MNEMONIC_OR||value!=UINT32_MAX){valid=false;break;}
        }
        if(!valid||!count||uint64_t(table)+uint64_t(count)*12>UINT32_MAX)continue;
        std::vector<uint32_t> filters,handlers,excepts;
        for(uint32_t i=0;valid&&i<count;++i) {
            uint32_t previous=0,filter=0,handler=0;
            if(!img.Read32(table+i*12,previous)||!img.Read32(table+i*12+4,filter)||
               !img.Read32(table+i*12+8,handler)||(previous!=UINT32_MAX&&previous>=i)||
               !entry(handler)||(filter&&!entry(filter))){valid=false;break;}
            if(filter) {
                uint32_t available=0;const auto* p=Bytes(handler,available);
                if(!p||available<3||p[0]!=0x8b||p[1]!=0x65||p[2]!=0xe8){valid=false;break;}
                excepts.push_back(handler);filters.push_back(filter);
            }
            handlers.push_back(handler);
        }
        if(!valid)continue;
        for(auto va:filters)MakeFunction(va);
        for(auto va:handlers)MakeFunction(va);
        for(auto va:excepts)if(functions.count(va)) {
            continuations.insert(va);continuation_stacks.emplace(va,-0x18);
        }
        seh_prologue_owners.insert(owner);
    }
    std::fprintf(stderr,"seh3: %zu verified helper owners,%zu saved-stack continuations;original filters/finally retained\n",
        seh_prologue_owners.size(),continuation_stacks.size());
}

std::vector<uint32_t> Analysis::Body(uint32_t entry) const {
    std::vector<uint32_t> out;
    std::set<uint32_t> seen;
    std::vector<uint32_t> work{entry};
    uint32_t stop = 0;
    if (auto e = cfg.function_ends.find(entry); e != cfg.function_ends.end()) stop = e->second;
    while (!work.empty()) {
        uint32_t va = work.back();
        work.pop_back();
        if (seen.count(va)) continue;
        if (va != entry && functions.count(va)) continue;
        auto it = insns_.find(va);
        if (it == insns_.end()) continue;
        if (stop && va + it->second.len > stop) continue;
        seen.insert(va);
        out.push_back(va);
        const Insn& in = it->second;
        uint32_t next = va + in.len;
        switch (in.flow) {
            case Flow::Normal:
            case Flow::Call:
            case Flow::CallIndirect:
                work.push_back(next);
                break;
            case Flow::Jcc:
                work.push_back(next);
                work.push_back(in.target);
                break;
            case Flow::Jmp:
                work.push_back(in.target);
                break;
            case Flow::JmpIndirect: {
                auto jt = jump_tables.find(va);
                if (jt != jump_tables.end())
                    for (uint32_t t : jt->second.targets) work.push_back(t);
                break;
            }
            default:
                break;
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}
