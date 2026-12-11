// Pair mode: where a reference title's library functions sit in another title.
// Included by xbe_scanner.cpp inside its namespace; uses its Image, Sig, Title and Config.
// It only proposes. It never writes signature tables: a reviewer checks each
// candidate, signs it with --sign and adds the row or variant, with its argument
// locations, by hand.

// what each part counts toward a candidate's score, over the parts the pair has
constexpr double kBodyWeight = 0.6;
constexpr double kCalleeWeight = 0.25;
constexpr double kConstantWeight = 0.15;
constexpr size_t kShortlist = 32;           // candidates per name scored in full, by forms in common
constexpr double kMinSize = 0.33;           // smaller over larger instruction count worth scoring
constexpr double kProposeScore = 0.6;       // a signing input comments out lower candidates
constexpr uint64_t kMaxDiffCells = 4u << 20; // alignment table bound for --diff
constexpr uint64_t kNameBit = 1ull << 63;   // set in name tokens only

// one function as token sequences
struct PairBody {
    uint32_t va = 0;
    Sig sig;                        // len, masked hash, section; constants, rets, entry registers
    std::vector<uint32_t> at;       // instruction addresses
    std::vector<uint64_t> bytes;    // each instruction's masked bytes: addresses and rel32 left out
    std::vector<uint64_t> forms;    // mnemonic and operand kinds: values and registers but esp/ebp left out
    std::vector<uint64_t> callees;  // each call or jump target outside it: its name, else its masked body
    std::vector<uint32_t> callee_at;  // and its address
    std::vector<uint64_t> sorted;   // forms, sorted
};

uint64_t Mix(uint64_t h, uint64_t v) { return h * kMul + v + 1; }

uint64_t NameToken(const std::string& n) {
    uint64_t h = 0;
    for (char ch : n) h = Mix(h, uint8_t(ch));
    return h | kNameBit;
}

uint64_t StackRegister(ZydisRegister r) {
    r = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, r);
    return r == ZYDIS_REGISTER_ESP || r == ZYDIS_REGISTER_EBP ? uint64_t(r) : 0;
}

// the same for two instructions that differ only in registers (other than the frame) and values
uint64_t Form(const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops) {
    uint64_t h = Mix(uint64_t(in.mnemonic), in.operand_count_visible);
    for (uint32_t i = 0; i < in.operand_count_visible; i++) {
        const ZydisDecodedOperand& op = ops[i];
        h = Mix(Mix(h, op.type), op.size);
        if (op.type == ZYDIS_OPERAND_TYPE_REGISTER) {
            h = Mix(Mix(h, ZydisRegisterGetClass(op.reg.value)), StackRegister(op.reg.value));
        } else if (op.type == ZYDIS_OPERAND_TYPE_MEMORY) {
            h = Mix(h, op.mem.base == ZYDIS_REGISTER_NONE ? 0 : 1 + StackRegister(op.mem.base));
            h = Mix(Mix(Mix(h, op.mem.index != ZYDIS_REGISTER_NONE), op.mem.scale), op.mem.disp.has_displacement);
        } else if (op.type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
            h = Mix(h, op.imm.is_relative);
        }
    }
    return h & ~kNameBit;
}

// masked body of a call target and of its own call targets, as signatures record callees; every
// target outside the swept code is alike
uint64_t BodyToken(const Title& t, uint32_t va, bool deep = true) {
    auto c = t.img.CodeAt(va);
    if (!c || !t.img.IsInstructionStart(va)) return 0;
    uint32_t len = ExtentBefore(t.img, *c, va, t.known);
    uint64_t h = Mix(t.img.Hash(va, len).value_or(0), len);
    if (deep)
        for (uint32_t target : t.img.ExternalTargets(va, len)) h = Mix(h, BodyToken(t, target, false));
    return h & ~kNameBit;
}

// names by address of one title, and the reference's named bodies
struct PairNames {
    std::map<uint32_t, std::string> at;
    const std::map<uint64_t, std::string>* bodies = nullptr;
};

// a named callee by its name; an unnamed one by the reference name of the same body, else by its body
uint64_t CalleeToken(const Title& t, const PairNames& names, uint32_t va) {
    if (auto it = names.at.find(va); it != names.at.end()) return NameToken(it->second);
    uint64_t body = BodyToken(t, va);
    if (auto it = names.bodies->find(body); body && it != names.bodies->end()) return NameToken(it->second);
    return body;
}

// full adds callees and the traced shape
PairBody MakeBody(const Title& t, const PairNames& names, uint32_t va, bool full) {
    PairBody b;
    b.va = va;
    auto c = t.img.CodeAt(va);
    if (!c || !t.img.IsInstructionStart(va)) return b;
    b.sig.len = ExtentBefore(t.img, *c, va, t.known);
    b.sig.hash = t.img.Hash(va, b.sig.len).value_or(0);
    b.sig.sec = c->name;
    for (uint32_t p = va; p - va < b.sig.len;) {
        size_t o = p - c->va;
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        size_t avail = std::min<size_t>(kMaxInsnLen, c->b.size() - o);
        uint32_t n = 1;
        uint64_t form = Mix(kMasked + 1, c->b[o]);  // a byte that does not decode stands for itself
        if (ZYAN_SUCCESS(ZydisDecoderDecodeFull(&t.img.dec, c->b.data() + o, avail, &in, ops))) {
            n = in.length;
            form = Form(in, ops);
        }
        b.at.push_back(p);
        b.forms.push_back(form);
        b.bytes.push_back(t.img.Hash(p, n).value_or(0));
        p += n;
    }
    b.sorted = b.forms;
    std::sort(b.sorted.begin(), b.sorted.end());
    b.callee_at = t.img.ExternalTargets(va, b.sig.len);
    if (!full) return b;
    t.img.Trace(va, b.sig.len, b.sig);
    for (uint32_t target : b.callee_at) b.callees.push_back(CalleeToken(t, names, target));
    return b;
}

// one title's bodies, made once
struct BodyCache {
    const Title& t;
    const PairNames& names;
    std::map<uint32_t, PairBody> quick;
    std::map<uint32_t, PairBody> full;
    const PairBody& Get(uint32_t va, bool f) {
        auto& cache = f ? full : quick;
        auto it = cache.find(va);
        if (it == cache.end()) it = cache.emplace(va, MakeBody(t, names, va, f)).first;
        return it->second;
    }
};

// longest common subsequence length, 64 positions of a per word (Crochemore et al. bit-vector form)
size_t Common(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
    if (a.empty() || b.empty()) return 0;
    size_t words = (a.size() + 63) / 64;
    std::unordered_map<uint64_t, std::vector<uint64_t>> match;
    for (size_t i = 0; i < a.size(); i++) {
        auto& m = match[a[i]];
        if (m.empty()) m.assign(words, 0);
        m[i / 64] |= 1ull << (i % 64);
    }
    std::vector<uint64_t> v(words, ~0ull);
    for (uint64_t token : b) {
        auto it = match.find(token);
        if (it == match.end()) continue;
        uint64_t carry = 0;
        for (size_t w = 0; w < words; w++) {
            uint64_t u = v[w] & it->second[w];
            uint64_t sum = v[w] + u;
            uint64_t out = sum < v[w];
            uint64_t total = sum + carry;
            out |= total < sum;
            v[w] = total | (v[w] & ~it->second[w]);
            carry = out;
        }
    }
    size_t zeros = 0;
    for (size_t w = 0; w < words; w++) {
        uint64_t used = w + 1 < words || a.size() % 64 == 0 ? ~0ull : (1ull << (a.size() % 64)) - 1;
        zeros += size_t(std::popcount(~v[w] & used));
    }
    return zeros;
}

// items two sorted lists have in common, repeats counted
template <class T>
size_t CommonSorted(const std::vector<T>& a, const std::vector<T>& b) {
    size_t i = 0;
    size_t j = 0;
    size_t both = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] < b[j]) i++;
        else if (b[j] < a[i]) j++;
        else both++, i++, j++;
    }
    return both;
}

double Ratio(size_t common, size_t a, size_t b) { return a + b ? 2.0 * double(common) / double(a + b) : 1.0; }

struct PairScore {
    uint32_t va = 0;
    double score = 0;
    double body = 0;
    double callees = -1;    // -1: neither has callees
    double constants = -1;  // -1: neither has constants
    size_t same = 0;        // instructions whose masked bytes line up
};

// instructions in common by masked bytes, and by forms
double BodySimilarity(const PairBody& r, const PairBody& c, size_t* same = nullptr) {
    size_t bytes = Common(r.bytes, c.bytes);
    if (same) *same = bytes;
    return (Ratio(bytes, r.bytes.size(), c.bytes.size()) +
            Ratio(Common(r.forms, c.forms), r.forms.size(), c.forms.size())) / 2;
}

// how alike two functions are: half their bodies, half their callees in order, depth levels down
double Alike(BodyCache& rc, const PairBody& r, BodyCache& tc, const PairBody& c, int depth) {
    double body = BodySimilarity(r, c);
    size_t n = r.callee_at.size();
    size_t m = c.callee_at.size();
    if (!depth || (!n && !m)) return body;
    double callees = 0;
    for (size_t i = 0; i < std::min(n, m); i++)
        callees += Alike(rc, rc.Get(r.callee_at[i], false), tc, tc.Get(c.callee_at[i], false), depth - 1);
    return (body + callees / double(std::max(n, m))) / 2;
}

// callees in common by name or body; or, in order, how alike each pair of callees is, where a library
// version changed a callee: then two wrappers with the same bytes differ only there
double CalleeSimilarity(BodyCache& rc, const PairBody& r, BodyCache& tc, const PairBody& c) {
    size_t n = r.callees.size();
    size_t m = c.callees.size();
    double exact = Ratio(Common(r.callees, c.callees), n, m);
    double graded = 0;
    for (size_t i = 0; i < std::min(n, m); i++) {
        bool both_named = r.callees[i] & c.callees[i] & kNameBit;
        if (r.callees[i] == c.callees[i]) graded += 1;
        else if (!both_named)
            graded += Alike(rc, rc.Get(r.callee_at[i], false), tc, tc.Get(c.callee_at[i], false), kCallDepth - 1);
    }
    return std::max(exact, graded / double(std::max(n, m)));
}

PairScore ScorePair(BodyCache& rc, const PairBody& r, BodyCache& tc, const PairBody& c) {
    PairScore s;
    s.va = c.va;
    s.body = BodySimilarity(r, c, &s.same);
    double sum = kBodyWeight * s.body;
    double weight = kBodyWeight;
    if (!r.callees.empty() || !c.callees.empty()) {
        s.callees = CalleeSimilarity(rc, r, tc, c);
        sum += kCalleeWeight * s.callees;
        weight += kCalleeWeight;
    }
    if (!r.sig.k.empty() || !c.sig.k.empty()) {
        size_t both = CommonSorted(r.sig.k, c.sig.k);
        s.constants = double(both) / double(r.sig.k.size() + c.sig.k.size() - both);
        sum += kConstantWeight * s.constants;
        weight += kConstantWeight;
    }
    s.score = sum / weight;
    return s;
}

// same bytes as the reference signature: which callee, if any, keeps the scan from matching
std::string CalleeDifference(const Image& img, uint32_t va, const Sig& s) {
    auto out = img.ExternalTargets(va, s.len);
    if (out.size() != s.calls.size())
        return "same bytes, " + std::to_string(out.size()) + " callees, reference " + std::to_string(s.calls.size());
    for (size_t i = 0; i < out.size(); i++) {
        const Sig& c = s.calls[i];
        if (c.len && img.Hash(out[i], c.len) != c.hash) return "same bytes, callee " + Hex(out[i]) + " differs";
        if (c.len && !c.leaf && !img.CallsMatch(out[i], c, true))
            return "same bytes, a callee of " + Hex(out[i]) + " differs";
    }
    return "same bytes and callees";
}

std::string Difference(const Image& img, const PairBody& r, const Sig& reference, const PairBody& c,
                       const PairScore& s) {
    std::string d;
    if (r.sig.len == c.sig.len && r.sig.hash == c.sig.hash) {
        d = CalleeDifference(img, c.va, reference);
    } else if (r.forms == c.forms) {
        size_t n = 0;
        for (size_t i = 0; i < r.bytes.size(); i++) n += r.bytes[i] != c.bytes[i];
        d = "same forms, " + std::to_string(n) + " with other registers or values";
    } else {
        d = "-" + std::to_string(r.bytes.size() - s.same) + " +" + std::to_string(c.bytes.size() - s.same) +
            " instructions";
    }
    if (Convention(r.sig) != Convention(c.sig)) d += "; " + Convention(c.sig);
    return d;
}

std::string InstructionText(const Title& t, uint32_t va) {
    static ZydisFormatter fmt = [] {
        ZydisFormatter f;
        ZydisFormatterInit(&f, ZYDIS_FORMATTER_STYLE_INTEL);
        return f;
    }();
    auto c = t.img.CodeAt(va);
    ZydisDecodedInstruction in;
    ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
    size_t o = va - c->va;
    size_t avail = std::min<size_t>(kMaxInsnLen, c->b.size() - o);
    char buf[256];
    if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&t.img.dec, c->b.data() + o, avail, &in, ops)) ||
        !ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&fmt, &in, ops, in.operand_count_visible, buf, sizeof buf, va,
                                                      nullptr)))
        std::snprintf(buf, sizeof buf, "db 0x%02X", c->b[o]);
    return buf;
}

// instruction alignment by masked bytes; changed lines with one line of context
void PrintDiff(const Title& ref, const PairBody& r, const Title& tgt, const PairBody& c) {
    size_t n = r.bytes.size();
    size_t m = c.bytes.size();
    if (uint64_t(n + 1) * (m + 1) > kMaxDiffCells) {
        std::printf("    (too long to align here)\n");
        return;
    }
    std::vector<uint32_t> lcs((n + 1) * (m + 1));
    auto at = [&](size_t i, size_t j) -> uint32_t& { return lcs[i * (m + 1) + j]; };
    for (size_t i = n; i-- > 0;)
        for (size_t j = m; j-- > 0;)
            at(i, j) = r.bytes[i] == c.bytes[j] ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
    struct Line { char op; size_t i, j; };
    std::vector<Line> lines;
    for (size_t i = 0, j = 0; i < n || j < m;) {
        if (i < n && j < m && r.bytes[i] == c.bytes[j]) lines.push_back({' ', i++, j++});
        else if (i < n && (j == m || at(i + 1, j) >= at(i, j + 1))) lines.push_back({'-', i++, 0});
        else lines.push_back({'+', 0, j++});
    }
    std::vector<bool> show(lines.size());
    for (size_t k = 0; k < lines.size(); k++)
        if (lines[k].op != ' ')
            for (size_t q = k ? k - 1 : 0; q <= k + 1 && q < lines.size(); q++) show[q] = true;
    bool gap = false;
    for (size_t k = 0; k < lines.size(); k++) {
        if (!show[k]) {
            gap = true;
            continue;
        }
        if (gap) std::printf("    ...\n");
        gap = false;
        const Line& l = lines[k];
        bool target = l.op == '+';
        uint32_t va = target ? c.at[l.j] : r.at[l.i];
        std::printf("    %c %-10s %s\n", l.op, Hex(va).c_str(), InstructionText(target ? tgt : ref, va).c_str());
    }
}

// a pairing title: [xbe] path is ignored, the executable is given
bool LoadPairTitle(const fs::path& xbe, const fs::path& cp, Title& t, PairNames& names) {
    t.cp = cp;
    if (!LoadConfig(cp, t.cfg) || !t.img.Load(xbe)) return false;
    if (t.cfg.code_sections.empty()) {
        std::fprintf(stderr, "%s: [xbe] code_sections is empty\n", cp.string().c_str());
        return false;
    }
    for (auto& [n, va] : t.cfg.symbols)
        if (va) {
            t.known.push_back(va);
            names.at.emplace(va, n);
        }
    for (auto& [va, n] : t.cfg.functions) t.known.push_back(va);
    t.img.Sweep(t.cfg.code_sections);
    t.known.insert(t.known.end(), t.img.calls.begin(), t.img.calls.end());
    std::sort(t.known.begin(), t.known.end());
    return true;
}

struct Proposal {
    std::string name;
    uint32_t va = 0;
    double score = 0;
    double lead = 0;
    std::string difference;
};

std::string TomlString(const std::string& s) {
    std::string r = "\"";
    for (char ch : s) r += ch == '"' || ch == '\\' ? std::string("\\") + ch : std::string(1, ch);
    return r + "\"";
}

// an input for --sign: the best candidates, and the target's found functions bounding extents as in its scan
bool WritePairSigning(const fs::path& out, const fs::path& xbe, const Title& tgt, const std::vector<Proposal>& ps) {
    std::string s = "# Signing input from xbe_symbols --pair. Review every address and its body first, then\n"
                    "# xbe_symbols --sign <this file> --out <signatures.toml>, and add reviewed rows by hand.\n"
                    "# Candidates scoring below " + std::to_string(kProposeScore).substr(0, 4) +
                    " are commented out.\n\n[xbe]\npath = " +
                    TomlString(fs::absolute(xbe).generic_string()) + "\ncode_sections = [";
    for (size_t i = 0; i < tgt.cfg.code_sections.size(); i++)
        s += (i ? ", " : "") + TomlString(tgt.cfg.code_sections[i]);
    s += "]\n\n# the target scan's functions\n[functions]\n";
    std::set<uint32_t> listed;
    for (auto& [n, va] : tgt.cfg.symbols)
        if (va && listed.insert(va).second) s += Hex(va) + " = " + TomlString(n) + "\n";
    s += "\n[symbols]\n";
    for (auto& p : ps) {
        char b[96];
        std::snprintf(b, sizeof b, "  # score %.2f, lead %.2f, ", p.score, p.lead);
        s += std::string(p.score < kProposeScore ? "# " : "") + p.name + " = " + Hex(p.va) + b + p.difference + "\n";
    }
    std::ofstream f(out, std::ios::binary);
    f << s;
    return bool(f.flush());
}

void PrintCandidate(const PairScore& s, const std::string& difference, double lead, bool first) {
    char callees[8] = "-";
    char constants[8] = "-";
    if (s.callees >= 0) std::snprintf(callees, sizeof callees, "%.2f", s.callees);
    if (s.constants >= 0) std::snprintf(constants, sizeof constants, "%.2f", s.constants);
    std::printf("  %-10s %.2f  body %.2f  callees %s  constants %s  %s", Hex(s.va).c_str(), s.score, s.body, callees,
                constants, difference.c_str());
    if (first) std::printf("  (lead %.2f)", lead);
    std::printf("\n");
}

// for each wanted reference name: the target's best unclaimed starts in the same section
int Pair(const std::vector<std::string>& a, const std::string& names_opt, size_t top, bool diff,
         const fs::path& sign_out) {
    if (!sign_out.empty() && fs::exists(sign_out)) {
        std::fprintf(stderr, "%s exists; choose a new file\n", sign_out.string().c_str());
        return 1;
    }
    Title ref;
    Title tgt;
    PairNames ref_names;
    PairNames tgt_names;
    if (!LoadPairTitle(a[0], a[1], ref, ref_names) || !LoadPairTitle(a[2], a[3], tgt, tgt_names)) return 1;
    std::map<uint64_t, std::string> bodies;
    for (auto& [va, n] : ref_names.at)
        if (uint64_t body = BodyToken(ref, va)) bodies.emplace(body, n);
    ref_names.bodies = &bodies;
    tgt_names.bodies = &bodies;

    std::vector<std::string> wanted;
    for (size_t p = 0; !names_opt.empty() && p != std::string::npos;) {
        size_t q = names_opt.find(',', p);
        std::string n = names_opt.substr(p, q == std::string::npos ? q : q - p);
        p = q == std::string::npos ? q : q + 1;
        if (!ref.cfg.symbols.count(n) || !ref.cfg.symbols.at(n)) {
            std::fprintf(stderr, "%s has no address in %s\n", n.c_str(), a[1].c_str());
            return 1;
        }
        wanted.push_back(n);
    }
    if (names_opt.empty())
        for (auto& [n, va] : ref.cfg.symbols)
            if (va && !(tgt.cfg.symbols.count(n) && tgt.cfg.symbols.at(n))) wanted.push_back(n);

    // the scan's likely starts, and every start after an end: Starts() leaves out those only a tail jump reaches
    std::map<std::string, std::set<uint32_t>> starts;
    for (uint32_t va : tgt.img.Starts()) starts[tgt.img.CodeAt(va)->name].insert(va);
    for (auto& c : tgt.img.code)
        for (size_t o = 0; o < c.b.size(); o++)
            if (c.start[o] && tgt.img.StartsAfterEnd(c.va + uint32_t(o))) starts[c.name].insert(c.va + uint32_t(o));
    BodyCache rc{ref, ref_names, {}, {}};
    BodyCache tc{tgt, tgt_names, {}, {}};

    std::printf("Pairing %zu names\n  reference %s\n  target    %s\n"
                "Candidates: the target's starts in the reference function's section that its scan did not name.\n"
                "Score: body %.2f, callees %.2f, constants %.2f, over the parts both have.\n"
                "Proposals only: review every candidate before signing it.\n",
                wanted.size(), a[1].c_str(), a[3].c_str(), kBodyWeight, kCalleeWeight, kConstantWeight);
    std::vector<Proposal> proposals;
    for (auto& n : wanted) {
        uint32_t rva = ref.cfg.symbols.at(n);
        const PairBody& r = rc.Get(rva, true);
        uint32_t own = tgt.cfg.symbols.count(n) ? tgt.cfg.symbols.at(n) : 0;
        if (!r.sig.len) {
            std::printf("\n%s: reference %s is not an instruction start\n", n.c_str(), Hex(rva).c_str());
            continue;
        }
        Sig reference = MakeSig(ref, rva);
        std::printf("\n%s: reference %s in %s, %s bytes, %zu instructions, %s%s\n", n.c_str(), Hex(rva).c_str(),
                    r.sig.sec.c_str(), Hex(r.sig.len).c_str(), r.at.size(), Convention(r.sig).c_str(),
                    own ? ("; target scan: " + Hex(own)).c_str() : "");
        auto section = starts.find(r.sig.sec);
        if (section == starts.end()) {
            std::printf("  the target has no swept %s section\n", r.sig.sec.c_str());
            continue;
        }
        std::vector<std::pair<double, uint32_t>> list;
        for (uint32_t va : section->second) {
            if (va != own && tgt_names.at.count(va)) continue;
            const PairBody& q = tc.Get(va, false);
            size_t x = r.forms.size();
            size_t y = q.forms.size();
            if (!y || double(std::min(x, y)) < kMinSize * double(std::max(x, y))) continue;
            list.push_back({Ratio(CommonSorted(r.sorted, q.sorted), x, y), va});
        }
        auto order = [](const auto& p, const auto& q) { return p.first != q.first ? p.first > q.first : p.second < q.second; };
        size_t keep = std::min(kShortlist, list.size());
        std::partial_sort(list.begin(), list.begin() + keep, list.end(), order);
        std::vector<PairScore> scored;
        for (size_t i = 0; i < keep; i++) scored.push_back(ScorePair(rc, r, tc, tc.Get(list[i].second, true)));
        std::sort(scored.begin(), scored.end(), [](const PairScore& p, const PairScore& q) {
            return p.score != q.score ? p.score > q.score : p.va < q.va;
        });
        if (scored.empty()) {
            std::printf("  no candidate of a similar size\n");
            continue;
        }
        double lead = scored.size() > 1 ? scored[0].score - scored[1].score : scored[0].score;
        // identical functions: the reference's place among them in link order, as the scan picks
        if (scored.size() > 1 && lead == 0) {
            const std::vector<uint32_t> mine = ref.img.Find({&reference})[0];
            const std::vector<uint32_t> theirs = tgt.img.Find({&reference})[0];
            auto nth = std::find(mine.begin(), mine.end(), rva);
            if (nth != mine.end() && mine.size() == theirs.size()) {
                uint32_t pick = theirs[size_t(nth - mine.begin())];
                auto p = std::find_if(scored.begin(), scored.end(), [&](const PairScore& s) { return s.va == pick; });
                if (p != scored.end()) std::rotate(scored.begin(), p, p + 1);
                std::printf("  %zu identical functions; link order picks number %zu\n", mine.size(),
                            size_t(nth - mine.begin()) + 1);
            }
        }
        for (size_t i = 0; i < std::min(top, scored.size()); i++) {
            std::string d = Difference(tgt.img, r, reference, tc.Get(scored[i].va, true), scored[i]);
            PrintCandidate(scored[i], d, lead, i == 0);
            if (!i) proposals.push_back({n, scored[i].va, scored[i].score, lead, d});
        }
        if (diff) PrintDiff(ref, r, tgt, tc.Get(scored[0].va, true));
    }
    if (!sign_out.empty() && !WritePairSigning(sign_out, a[2], tgt, proposals)) {
        std::fprintf(stderr, "cannot write %s\n", sign_out.string().c_str());
        return 1;
    }
    return 0;
}
