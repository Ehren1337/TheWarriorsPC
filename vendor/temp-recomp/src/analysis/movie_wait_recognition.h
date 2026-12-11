#pragma once

#include "analysis.h"

#include <algorithm>
#include <initializer_list>
#include <limits>
#include <span>

namespace temp_recomp {

struct MovieAudioRingCandidate {
    uint32_t entry;
    static constexpr uint32_t query_in_pump = 0x3c;
    static constexpr uint32_t clock_call = 0xbe;
    static constexpr uint32_t recovery_compare = 0xd3;
    static constexpr uint32_t fill_loaded = 0xe5;
    static constexpr uint32_t empty_previous = 0x117;
    static constexpr uint32_t empty_available = 0x11b;
    static constexpr uint32_t resync = 0x125;
};

// Decoded addresses refer to the input image. The runtime still needs to prove
// the actual indirect targets and idle outcome before waiting.
struct MovieWaitCandidate {
    uint32_t retry;
    uint32_t call;  // the predicate call inside the retry loop
    uint32_t predicate;
    uint32_t clock_compare;
    uint32_t service_call;
    uint32_t service;
    uint32_t idle_store;
    uint32_t acquire_callback;
    uint32_t release_callback;
    uint32_t audio_pump;
    uint32_t audio_guard;
    uint32_t update_clock;
    uint32_t wait_import;
    uint32_t release_import;
    std::vector<uint32_t> originals;
    std::optional<MovieAudioRingCandidate> audio_ring;
};

// A later revision of the same player whose frame check returns "keep
// waiting" without the service worker. The host may only add a short sleep
// after the original pass compared the elapsed frame time with its period.
struct MovieFrameWaitCandidate {
    uint32_t retry;
    uint32_t call;
    uint32_t predicate;
    uint32_t compare;  // cmp ecx,eax: ecx = elapsed ms, eax = frame period ms
    std::vector<uint32_t> originals;
};

namespace movie_wait_detail {
using Bytes = std::span<const uint8_t>;

inline uint32_t Word(Bytes bytes, size_t at) {
    return uint32_t(bytes[at]) | uint32_t(bytes[at+1]) << 8 |
           uint32_t(bytes[at+2]) << 16 | uint32_t(bytes[at+3]) << 24;
}

inline uint32_t Relative(Bytes bytes, uint32_t entry, uint32_t offset) {
    return entry + offset + 4 + Word(bytes, offset);
}

// Only operand bytes subsequently checked as relocations are masked. The
// remaining encoding pins branches, operand widths, fields and stack effects.
inline bool Match(Bytes bytes, size_t size, std::initializer_list<size_t> relocations,
                  uint64_t expected) {
    if (bytes.size() != size) return false;
    uint64_t hash = 14695981039346656037ull;
    auto next = relocations.begin();
    for (size_t i = 0; i < bytes.size(); ++i) {
        const bool relocated = next != relocations.end() && i >= *next;
        hash = (hash ^ (relocated ? 0 : bytes[i])) * 1099511628211ull;
        if (relocated && i == *next + 3) ++next;
    }
    return hash == expected;
}

class Image {
public:
    explicit Image(const Analysis& analysis) : analysis_(analysis) {}

    Bytes Code(uint32_t start, size_t size) const {
        const auto* section = analysis_.img.SectionAt(start);
        const auto offset = analysis_.img.Offset(start);
        if (!section || !(section->flags & xbe::kExecutable) || offset < 0 ||
            uint64_t(start) + size > uint64_t(section->va) + section->rsize ||
            uint64_t(offset) + size > analysis_.img.file.size()) return {};
        return std::span(analysis_.img.file).subspan(size_t(offset), size);
    }

    bool WritableWord(uint32_t address) const {
        const auto* section = analysis_.img.SectionAt(address);
        return !(address & 3) && section && (section->flags & xbe::kWritable) &&
            uint64_t(address) + 4 <= uint64_t(section->va) + section->vsize;
    }

    bool HasImageByte(uint32_t address) const {
        const auto offset = analysis_.img.Offset(address);
        return offset >= 0 && size_t(offset) < analysis_.img.file.size();
    }

    bool Import(uint32_t address, uint32_t ordinal) const {
        const uint32_t base = analysis_.img.kernel_thunk;
        if (address < base || (address-base) % 4 || (address-base) / 4 >= 4096) return false;
        uint32_t value;
        for (uint32_t at = base; at < address; at += 4)
            if (!analysis_.img.Read32(at, value) || !(value & 0x80000000u)) return false;
        return analysis_.img.Read32(address, value) && value == (0x80000000u | ordinal);
    }

    bool CleanSpan(uint32_t start, uint32_t size, bool own_entry) const {
        if (size > std::numeric_limits<uint32_t>::max() - start) return false;
        const uint32_t end = start + size;
        const auto inside = [=](uint32_t address) { return address >= start && address < end; };
        auto entry = analysis_.functions.lower_bound(start + unsigned(own_entry));
        if ((entry != analysis_.functions.end() && inside(*entry)) ||
            InRange(analysis_.continuations, start, end) || InRange(analysis_.cfg.trace, start, end)) return false;
        const auto hook = analysis_.cfg.hooks.lower_bound(start);
        if (hook != analysis_.cfg.hooks.end() && inside(hook->first)) return false;
        return std::none_of(analysis_.cfg.symbols.begin(), analysis_.cfg.symbols.end(),
            [&](const auto& item) { return item.second && inside(item.second); });
    }

    bool Body(uint32_t start, uint32_t size) const {
        if (!analysis_.functions.contains(start) || !CleanSpan(start, size, true)) return false;
        uint32_t next = start;
        for (const uint32_t at : analysis_.Body(start)) {
            const auto* insn = analysis_.InsnAt(at);
            if (at != next || !insn || !insn->len || insn->flow == Flow::Invalid) return false;
            next += insn->len;
        }
        return next == start + size;
    }

    bool Instructions(uint32_t start, uint32_t size, bool own_entry) const {
        if (!CleanSpan(start,size,own_entry)) return false;
        const uint32_t end = start + size;
        for (auto at = start; at < end;) {
            const auto* insn = analysis_.InsnAt(at);
            if (!insn || !insn->len || insn->len > end-at || insn->flow == Flow::Invalid) return false;
            at += insn->len;
        }
        return true;
    }

    bool CallAt(uint32_t at, uint32_t target) const {
        const auto* insn = analysis_.InsnAt(at);
        return insn && insn->len == 5 && insn->flow == Flow::Call && insn->target == target &&
            analysis_.functions.contains(target);
    }

    bool HasOnlyHeadEntry(uint32_t start, uint32_t size) const {
        const auto inside = [=](uint32_t at) { return at > start && at-start < size; };
        for (const auto& [at, insn] : analysis_.insns_) {
            if (insn.flow != Flow::Call && insn.flow != Flow::Jmp && insn.flow != Flow::Jcc) continue;
            if (inside(insn.target) && (at < start || at-start >= size)) return false;
        }
        for (const auto& [at, table] : analysis_.jump_tables)
            for (auto target : table.targets)
                if (inside(target)) return false;
        return true;
    }

private:
    static bool InRange(const std::set<uint32_t>& addresses, uint32_t start, uint32_t end) {
        const auto it = addresses.lower_bound(start);
        return it != addresses.end() && *it < end;
    }

    const Analysis& analysis_;
};

inline bool SameCell(const Image& image, Bytes bytes, std::initializer_list<size_t> offsets) {
    const uint32_t first = Word(bytes, *offsets.begin());
    return image.WritableWord(first) && std::all_of(offsets.begin(), offsets.end(),
        [&](size_t i) { return Word(bytes, i) == first; });
}

inline bool MovieClock(const Image& image, uint32_t clock, std::vector<uint32_t>& originals) {
    const auto b = image.Code(clock, 279);
    // +18 and +38 push the frequency and counter cells, +91 tail-jumps to the
    // tick reader. They are image addresses, so they are checked, not hashed.
    if (!Match(b, 279, {1,18,24,29,38,43,49,54,61,74,80,91,96,102,114,119,129,135,158,164,171,
                         179,185,193,203,231,260,268}, 0x4c279a213cda9323ull) ||
        !image.Body(clock, 279)) return false;
    if (Word(b,18)!=Word(b,74) || Word(b,80)!=Word(b,18)+4 ||
        Word(b,38)!=Word(b,129) || Word(b,135)!=Word(b,38)+4) return false;
    if (!SameCell(image,b,{1,24}) || !SameCell(image,b,{49,203,268}) ||
        !SameCell(image,b,{61,185,260}) || !SameCell(image,b,{74,96,171}) ||
        !SameCell(image,b,{80,102,164}) || !SameCell(image,b,{193,231}) ||
        !image.WritableWord(Word(b,129)) || !image.WritableWord(Word(b,135))) return false;
    const std::set<uint32_t> state{Word(b,1),Word(b,49),Word(b,61),Word(b,74),Word(b,80),
                                   Word(b,129),Word(b,135),Word(b,193)};
    if (state.size() != 8) return false;
    const uint32_t get_frequency=Relative(b,clock,29);
    const uint32_t get_counter=Relative(b,clock,43);
    const uint32_t get_tick=Relative(b,clock,54);
    const auto frequency=image.Code(get_frequency,21), counter=image.Code(get_counter,21);
    const auto tick=image.Code(get_tick,8);
    if (Relative(b,clock,114)!=get_counter || Relative(b,clock,119)!=get_tick ||
        Relative(b,clock,91)!=get_tick ||
        !Match(frequency,21,{2},0x8fc4b01b7936d4f9ull) ||
        !Match(counter,21,{2},0x8fc4b01b7936d4f9ull) ||
        !Match(tick,8,{1},0x5145aa8f925da654ull) ||
        !image.Import(Word(frequency,2),127) || !image.Import(Word(counter,2),126) ||
        !image.Import(Word(tick,1),156)) return false;
    const uint32_t mul=Relative(b,clock,158), div=Relative(b,clock,179);
    if (!image.Body(get_counter,21) || !image.Body(get_frequency,21) || !image.Body(get_tick,8) ||
        !Match(image.Code(mul,52),52,{},0x584d4172fd9d4bafull) || !image.Body(mul,52) ||
        !Match(image.Code(div,104),104,{},0xeb1e13206e5e87e4ull) || !image.Body(div,104)) return false;
    originals.insert(originals.end(),{clock,get_frequency,get_counter,get_tick,mul,div});
    return true;
}

struct LockSites { uint32_t wait, release; };

inline std::optional<LockSites> LockWrappers(const Image& image, uint32_t acquire, uint32_t release,
                                              std::vector<uint32_t>& originals) {
    const auto a=image.Code(acquire,39), r=image.Code(release,24);
    if (!Match(a,39,{19},0x485f93863f433a57ull) || !image.Body(acquire,39) ||
        !Match(r,24,{17},0xcaa040c305598324ull) || !image.Body(release,24)) return {};
    const uint32_t wait=Relative(a,acquire,19), signal=Relative(r,release,17);
    const auto w=image.Code(wait,18), s=image.Code(signal,32);
    if (!Match(w,18,{11},0x093ecd9de440160dull) || !image.Body(wait,18) ||
        !Match(s,32,{8,23},0x979ae42cbbce8057ull) || !image.Body(signal,32) ||
        !image.Import(Word(s,8),221)) return {};
    const uint32_t wait_ex=Relative(w,wait,11);
    const auto x=image.Code(wait_ex,68);
    if (!Match(x,68,{14,31,56},0xa20acb085c920811ull) || !image.Body(wait_ex,68) ||
        !image.Import(Word(x,31),234) || Relative(x,wait_ex,56)!=Relative(s,signal,23)) return {};
    const uint32_t timeout=Relative(x,wait_ex,14);
    if (!Match(image.Code(timeout,46),46,{},0xe4f22a72c1a826cdull) || !image.Body(timeout,46)) return {};
    originals.insert(originals.end(),{acquire,release,wait,wait_ex,signal,timeout});
    return LockSites{wait_ex+29,signal+6};
}

struct Predicate {
    uint32_t clock, gate, acquire, release, audio, update;
    LockSites locks;
    std::vector<uint32_t> originals;
};

inline std::optional<Predicate> MoviePredicate(const Image& image, uint32_t entry) {
    const auto b=image.Code(entry,509);
    if (!Match(b,509,{61,82,87,128,449,462,484,491},0xba9f351b92610c07ull) ||
        !image.Body(entry,509) || !SameCell(image,b,{449,484})) return {};
    const uint32_t audio=Relative(b,entry,82), clock=Relative(b,entry,87);
    const uint32_t update=Relative(b,entry,128), gate=Word(b,449);
    const uint32_t acquire=Relative(b,entry,462), release=Relative(b,entry,491);
    const auto work=image.Code(audio,515);
    // Some images expose decoded continuation entries in the active audio
    // arm. The admissible idle path is the early zero-callback test and the
    // shared epilogue. Neither may have alternate entries or hooks.
    if (!Match(work,515,{41,47,496,503},0x2ed1916c690580b1ull) ||
        !image.Instructions(audio,29,true) || !image.Instructions(audio+507,8,false) ||
        !SameCell(image,work,{41,496}) || Word(work,41)==gate ||
        Relative(work,audio,47)!=acquire || Relative(work,audio,503)!=release ||
        !image.CallAt(entry+60,Relative(b,entry,61)) ||
        !Match(image.Code(update,90),90,{},0x8c4c44f67d60fb31ull) || !image.Body(update,90)) return {};
    std::vector<uint32_t> originals{entry,audio,update};
    if (!MovieClock(image,clock,originals)) return {};
    const auto locks=LockWrappers(image,acquire,release,originals);
    if (!locks) return {};
    return Predicate{clock,gate,acquire,release,audio,update,*locks,std::move(originals)};
}

inline std::optional<MovieAudioRingCandidate> MovieAudioRing(const Analysis& analysis, const Image& image,
                                                            const Predicate& predicate) {
    const auto cursor = analysis.cfg.symbols.find("IDirectSoundBuffer_GetCurrentPosition");
    if (cursor == analysis.cfg.symbols.end() || !cursor->second ||
        !image.Instructions(predicate.audio, 0x46, true) ||
        !image.HasOnlyHeadEntry(predicate.audio, 0x46)) return {};

    using Ring = MovieAudioRingCandidate;
    std::optional<Ring> match;
    for (const uint32_t entry : analysis.functions) {
        const auto body = image.Code(entry, 0x164);
        if (!Match(body, 0x164, {0x53,0x9f,0xa4,0xbf,0x136}, 0xe0de3bfff93a5c9bull) ||
            !image.Body(entry, 0x164) || !image.HasOnlyHeadEntry(entry, 0x164) ||
            !image.CallAt(entry+0x52, cursor->second) || !image.CallAt(entry+Ring::clock_call, predicate.clock) ||
            !image.HasImageByte(Word(body, 0x9f)) ||
            !image.CallAt(entry+0xa3, Relative(body, entry, 0xa4)) ||
            !image.CallAt(entry+0x135, Relative(body, entry, 0x136))) continue;

        // The original fast return is inside a looping DirectSound ring cursor
        // query. The recovered/rebased and data-ready arms remain guest work.
        if (match) return {};
        match = Ring{entry};
    }
    return match;
}

struct RetryLoop { uint32_t retry, call, predicate; };

// The title's retry loop passes the player object and repeats while the
// predicate returns nonzero. Three caller encodings are accepted exactly:
//   mov eax,[esi]; push eax; call P; test eax,eax; jnz retry          (12 bytes)
//   push r32; call P; test eax,eax; jnz retry                         (10 bytes)
//   mov r32,[r32+disp8]; push r32; call P; test eax,eax; jnz retry    (13 bytes)
inline std::optional<RetryLoop> FindRetryLoop(const Image& image, uint32_t branch, const Insn& insn) {
    if (insn.flow != Flow::Jcc || branch < 8) return {};
    uint32_t retry=0, call=0, size=0;
    if (branch >= 10 && insn.target == branch-10) {
        const auto b=image.Code(branch-10,12);
        if (!Match(b,12,{4},0x62406ddbdfef1318ull)) return {};
        retry=branch-10; call=retry+3; size=12;
    } else if (insn.target == branch-8) {
        const auto b=image.Code(branch-8,10);
        if (b.size()!=10 || (b[0]&0xf8)!=0x50 || b[0]==0x54 || b[1]!=0xe8 ||
            b[6]!=0x85 || b[7]!=0xc0 || b[8]!=0x75 || b[9]!=0xf6) return {};
        retry=branch-8; call=retry+1; size=10;
    } else if (branch >= 11 && insn.target == branch-11) {
        const auto b=image.Code(branch-11,13);
        const unsigned reg = b.size()==13 ? (b[1]>>3)&7 : 4;
        if (b.size()!=13 || b[0]!=0x8b || (b[1]&0xc0)!=0x40 || (b[1]&7)==4 || reg==4 ||
            b[3]!=0x50+reg || b[4]!=0xe8 || b[9]!=0x85 || b[10]!=0xc0 || b[11]!=0x75 || b[12]!=0xf3) return {};
        retry=branch-11; call=retry+4; size=13;
    } else return {};
    if (!image.Instructions(retry,size,false)) return {};
    const uint32_t predicate=Relative(image.Code(retry,size),retry,call-retry+1);
    if (!image.CallAt(call,predicate) || !image.HasOnlyHeadEntry(retry,size)) return {};
    return RetryLoop{retry,call,predicate};
}

// The later millisecond clock: rdtsc-based counter, constant frequency, tick
// count drift check. Its eight state words are image cells.
inline bool MovieFrameClock(const Image& image, uint32_t clock, std::vector<uint32_t>& originals) {
    const auto b = image.Code(clock, 276);
    if (!Match(b, 276, {1,16,22,27,36,41,47,52,57,70,76,81,91,97,111,116,126,132,155,161,168,
                         176,182,190,200,228,257,265}, 0x951332a0c9b8bc79ull) ||
        !image.Body(clock, 276)) return false;
    if (!SameCell(image,b,{1,22}) || !SameCell(image,b,{16,70,91,168}) || !SameCell(image,b,{36,126}) ||
        !SameCell(image,b,{76,97,161}) || !SameCell(image,b,{47,200,265}) ||
        !SameCell(image,b,{57,182,257}) || !SameCell(image,b,{190,228}) ||
        Word(b,76)!=Word(b,16)+4 || Word(b,132)!=Word(b,36)+4) return false;
    const std::set<uint32_t> state{Word(b,1),Word(b,16),Word(b,36),Word(b,47),Word(b,57),Word(b,190)};
    if (state.size() != 6) return false;
    const uint32_t frequency=Relative(b,clock,27), counter=Relative(b,clock,41), tick=Relative(b,clock,52);
    const uint32_t div=Relative(b,clock,155), mul=Relative(b,clock,176);
    const auto t=image.Code(tick,8);
    if (Relative(b,clock,111)!=counter || Relative(b,clock,81)!=tick || Relative(b,clock,116)!=tick ||
        !Match(image.Code(frequency,20),20,{},0x680cf810e64efdbbull) || !image.Body(frequency,20) ||
        !Match(image.Code(counter,17),17,{},0x32c10e18c493725bull) || !image.Body(counter,17) ||
        !Match(t,8,{1},0x5145aa8f925da654ull) || !image.Body(tick,8) || !image.Import(Word(t,1),156) ||
        !Match(image.Code(div,52),52,{},0x584d4172fd9d4bafull) || !image.Body(div,52) ||
        !Match(image.Code(mul,104),104,{},0xeb1e13206e5e87e4ull) || !image.Body(mul,104)) return false;
    originals.insert(originals.end(),{clock,frequency,counter,tick,div,mul});
    return true;
}

// The frame check returns 1 while the next frame is not due. Every pass reads
// the clock, pumps sound and may service reads under a zero-timeout try-lock
// that it releases before returning. The compare at +0x119 jumps to the
// "keep waiting" arm when elapsed < period.
inline std::optional<std::vector<uint32_t>> MovieFramePredicate(const Image& image, uint32_t entry) {
    const auto b=image.Code(entry,546);
    if (!Match(b,546,{60,84,90,129,485,498,520,527},0xeea4bf4e37dd2b11ull) ||
        !image.Body(entry,546) || !SameCell(image,b,{485,520})) return {};
    for (const uint32_t at : {59u,83u,89u,128u,497u,526u})
        if (!image.CallAt(entry+at,Relative(b,entry,at+1))) return {};
    const uint32_t acquire=Relative(b,entry,498), release=Relative(b,entry,527);
    if (!Match(image.Code(acquire,39),39,{19},0x485f93863f433a57ull) || !image.Body(acquire,39) ||
        !Match(image.Code(release,24),24,{17},0xcaa040c305598324ull) || !image.Body(release,24)) return {};
    std::vector<uint32_t> originals{entry,acquire,release};
    if (!MovieFrameClock(image,Relative(b,entry,90),originals)) return {};
    return originals;
}

} // namespace movie_wait_detail

inline std::vector<MovieWaitCandidate> FindMovieWaitCandidates(const Analysis& analysis) {
    using namespace movie_wait_detail;
    const Image image(analysis);
    std::vector<MovieWaitCandidate> found;
    for (const auto& [branch, insn] : analysis.insns_) {
        const auto loop=FindRetryLoop(image,branch,insn);
        if (!loop) continue;
        const auto [retry, call, predicate] = *loop;
        const auto plan=MoviePredicate(image,predicate);
        if (!plan) continue;
        uint32_t service=0, acquire=0, release=0;
        bool ambiguous=false;
        for (const auto entry : analysis.functions) {
            const auto callback=image.Code(entry,25);
            if (Match(callback,25,{6,18},0x0f2b94d949f9e0ccull) &&
                Word(callback,6)==plan->gate && image.Body(entry,25)) {
                const uint32_t target=Relative(callback,entry,18);
                if (target==plan->acquire) { ambiguous|=acquire!=0; acquire=entry; }
                if (target==plan->release) { ambiguous|=release!=0; release=entry; }
            }
            const auto worker=image.Code(entry,397);
            if (Match(worker,397,{104,138,276,284},0x378a3f6fe3baa83eull) &&
                Relative(worker,entry,104)==plan->clock && Relative(worker,entry,284)==plan->clock &&
                image.CallAt(entry+137,Relative(worker,entry,138)) &&
                image.CallAt(entry+275,Relative(worker,entry,276)) && image.Body(entry,397)) {
                ambiguous|=service!=0;
                service=entry;
            }
        }
        if (ambiguous || !service || !acquire || !release) continue;
        auto originals=plan->originals;
        originals.insert(originals.end(),{service,acquire,release});
        found.push_back({retry,call,predicate,predicate+0x121,predicate+0x1dd,service,service+0x151,
                         acquire,release,plan->audio,plan->audio+0x0f,plan->update,
                         plan->locks.wait,plan->locks.release,std::move(originals),
                         MovieAudioRing(analysis,image,*plan)});
    }
    std::ranges::sort(found, {}, &MovieWaitCandidate::retry);
    return found;
}

inline std::vector<MovieFrameWaitCandidate> FindMovieFrameWaitCandidates(const Analysis& analysis) {
    using namespace movie_wait_detail;
    const Image image(analysis);
    std::vector<MovieFrameWaitCandidate> found;
    for (const auto& [branch, insn] : analysis.insns_) {
        const auto loop=FindRetryLoop(image,branch,insn);
        if (!loop) continue;
        auto originals=MovieFramePredicate(image,loop->predicate);
        if (!originals) continue;
        found.push_back({loop->retry,loop->call,loop->predicate,loop->predicate+0x119,std::move(*originals)});
    }
    std::ranges::sort(found, {}, &MovieFrameWaitCandidate::retry);
    return found;
}

} // namespace temp_recomp
