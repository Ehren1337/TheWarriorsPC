// Opt-in cost policy for the already-recognized native constant writer.
// Each game still needs integration checks; this is not universal performance.
#pragma once
#include <cstdint>
#include <string_view>
namespace temp_recomp {
enum class InlineConstantPolicy : uint8_t { Reference, NativeAll, NativeLarge, NativeRequired, Native24Required };
constexpr InlineConstantPolicy ParseInlineConstantPolicy(const char* value) {
    const std::string_view text=value?value:"";
    return text=="native24"?InlineConstantPolicy::Native24Required:
           text=="required"?InlineConstantPolicy::NativeRequired:
           text=="1"?InlineConstantPolicy::NativeAll:
           text=="auto"?InlineConstantPolicy::NativeLarge:InlineConstantPolicy::Reference;
}
// Native24Required selects only 24-word calls. Other calls stay unselected.
// Both required policies reject selected admission failures explicitly.
// NativeRequired never chooses the packet writer; admission failure is an
// explicit unsupported-operation error at the runtime boundary.
// The explicit comparison modes retain their original cost policies.
// Conservative CPU crossover: smaller updates keep the existing writer.
// Eligibility, alias, ABI, ordering and original fallback checks stay in place.
constexpr bool TryInlineConstantPolicy(InlineConstantPolicy policy,uint32_t words) {
    return policy==InlineConstantPolicy::NativeRequired || policy==InlineConstantPolicy::NativeAll ||
          (policy==InlineConstantPolicy::NativeLarge&&words>=24) ||
          (policy==InlineConstantPolicy::Native24Required&&words==24);
}
}
