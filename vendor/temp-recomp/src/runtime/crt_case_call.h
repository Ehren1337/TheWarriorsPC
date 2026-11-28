#pragma once
// Included after the generated CPU operations so the call uses their exact
// guest addressing and stack writes.
#include <atomic>
#include <cstdlib>
#include <cstring>
#include "crt_ascii_compare.h"

namespace kernel { extern uint8_t* g_base; }

namespace temp_recomp {
namespace crt_policy {
enum class Mode : uint8_t { Unknown, Native, Reference };
inline constinit std::atomic<Mode> cached{Mode::Unknown};

[[gnu::noinline]] inline Mode Initialize() {
    // Keep the environment lookup and its thread-safe initialization on the
    // first-use path. The published value carries no other mutable state.
    static const Mode selected = [] {
        const char* value = std::getenv("TEMP_RECOMP_CRT_ASCII");
        return value && std::strcmp(value, "reference") == 0 ? Mode::Reference : Mode::Native;
    }();
    cached.store(selected, std::memory_order_relaxed);
    return selected;
}
}

inline bool GuestCrtAsciiLocale(uint32_t locale_address) {
    uint32_t locale;
    std::memcpy(&locale, kernel::g_base + locale_address, sizeof locale);
    return locale == 0;
}

// A loop can branch on the process mode once it has been initialized. Only
// the ordinary call path initializes it and the guest locale stays live.
inline bool GuestCrtPolicyIsPublishedNative() {
    return crt_policy::cached.load(std::memory_order_relaxed) == crt_policy::Mode::Native;
}

inline bool GuestCrtAsciiEnabled(uint32_t locale_address) {
    using crt_policy::Mode;
    auto selected = crt_policy::cached.load(std::memory_order_relaxed);
    if (selected == Mode::Unknown) [[unlikely]] selected = crt_policy::Initialize();
    return selected == Mode::Native && GuestCrtAsciiLocale(locale_address);
}

// Both generated calls and the Xbox entry point share the cdecl ABI path.
template<uint32_t Locale, X86Func* Original, bool NativePolicy = false>
[[gnu::always_inline]] inline void CallGuestCrtCaseCompare(
    X86Context& __restrict ctx, uint8_t* base) {
    if (!(NativePolicy ? GuestCrtAsciiLocale(Locale) : GuestCrtAsciiEnabled(Locale))) {
        Original(ctx, base);
        return;
    }

    const uint32_t sp = ctx.esp;
    X86_MEM32(sp - 4) = ctx.ebp;
    X86_MEM32(sp - 8) = ctx.edi;
    X86_MEM32(sp - 12) = ctx.esi;
    X86_MEM32(sp - 16) = ctx.ebx;
    const uint32_t first = X86_MEM32(sp + 4);
    const uint32_t second = X86_MEM32(sp + 8);
    const auto result = CompareGuestAsciiCase(base, first, second, uint8_t(ctx.ecx));
    ctx.eax = uint32_t(result.value);
    ctx.ecx = (ctx.ecx & 0xffffff00u) | result.cl;
    ctx.esp = sp + 4;
}
}
