// Compiler binds only automatically proved stack sites; runtime still validates
// context, ABI, backing domains, arena ownership and older-effect ordering.
#pragma once
#include "cpu/x86_ops.h"
#include <atomic>
namespace d3d {
extern std::atomic<bool> g_native_stack_uniform_direct24_enabled;
inline bool NativeStackUniformDirect24Enabled()noexcept {
    return g_native_stack_uniform_direct24_enabled.load(std::memory_order_acquire);
}
void InitializeNativeStackUniformDirect24();
void NativeStackUniformDirect24(X86Context&,uint8_t*,uint32_t site_index);
} // namespace d3d
