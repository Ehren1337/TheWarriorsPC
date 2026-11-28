// Compiler-selected dynamic stack-source uploads. Default remains reference.
#pragma once
#include "cpu/x86_ops.h"
#include <atomic>
namespace d3d {
extern std::atomic<bool> g_native_stack_source_enabled;
inline bool NativeStackSourceEnabled() noexcept {
    return g_native_stack_source_enabled.load(std::memory_order_acquire);
}
void InitializeNativeStackSource();
void NativeStackSource(X86Context&,uint8_t*,uint32_t site_index);
}
