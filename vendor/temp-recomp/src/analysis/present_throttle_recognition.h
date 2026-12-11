// Older Direct3D present throttle. No title identities, hooks or payloads.
#pragma once

#include "movie_wait_recognition.h"

#include <optional>

namespace temp_recomp {

// The reviewed 3925 D3DDevice_Present keeps at most two undisplayed frames.
// Before queuing another one it repeats a counted delay helper until the
// device's displayed count catches up with its submitted count. The runtime
// publishes the displayed count only after actual native display, so the
// host may sleep between the original checks until that publication.
struct PresentThrottle {
    uint32_t present;
    uint32_t delay_call;  // call to the delay helper, the loop head
    uint32_t delay;
    static constexpr uint32_t displayed = 0x2518;  // device word, reviewed 3925 layout
    static constexpr uint32_t submitted = 0x2b60;
    static constexpr uint32_t limit = 2;
};

// The present entry is itself a reviewed symbol, so the generic clean-span
// check (which rejects any named address) does not apply. Require contiguous
// decoded instructions, no other function entry and no hook inside the span.
inline bool DecodedSpan(const Analysis& analysis, uint32_t start, uint32_t size) {
    const uint32_t end = start + size;
    const auto next = analysis.functions.upper_bound(start);
    if (next != analysis.functions.end() && *next < end) return false;
    const auto hook = analysis.cfg.hooks.lower_bound(start);
    if (hook != analysis.cfg.hooks.end() && hook->first < end) return false;
    for (uint32_t at = start; at < end;) {
        const auto* insn = analysis.InsnAt(at);
        if (!insn || !insn->len || insn->len > end - at || insn->flow == Flow::Invalid) return false;
        at += insn->len;
    }
    return true;
}

inline std::optional<PresentThrottle> FindPresentThrottle(const Analysis& analysis) {
    using namespace movie_wait_detail;
    const auto present = analysis.cfg.symbols.find("D3DDevice_Present");
    const auto device = analysis.cfg.data.find("D3D_pDevice");  // recovered data location
    if (present == analysis.cfg.symbols.end() || !present->second ||
        device == analysis.cfg.data.end() || !device->second) return {};
    const Image image(analysis);
    const uint32_t entry = present->second;
    // sub esp,8; push esi; mov esi,[device]; push 2; call; read both counts;
    // while (submitted - displayed >= 2) { call delay; reread; } inc submitted
    const auto b = image.Code(entry, 0x42);
    if (!Match(b, 0x42, {6, 13, 37}, 0xe4ded04340724fdaull) || !DecodedSpan(analysis, entry, 0x42) ||
        Word(b, 6) != device->second || !image.WritableWord(device->second) ||
        !image.CallAt(entry + 12, Relative(b, entry, 13))) return {};
    const uint32_t delay = Relative(b, entry, 37);
    // push ecx; [esp]=400; repeat dec [esp] until zero; pop ecx; ret. It only
    // spends time: its single stack slot and eax are dead at the call site.
    if (!image.CallAt(entry + 36, delay) || !Match(image.Code(delay, 29), 29, {}, 0xac3315cf75f0bbcbull) ||
        !image.Body(delay, 29) || !image.HasOnlyHeadEntry(entry + 36, 0x18)) return {};
    return PresentThrottle{entry, entry + 36, delay};
}

} // namespace temp_recomp
