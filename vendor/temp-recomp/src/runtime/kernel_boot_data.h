#pragma once

#include <cstdint>

namespace kernel {

struct KernelClockImports {
    bool tick_count = false;
    bool interrupt_time = false;
    bool system_time = false;

    void Observe(uint32_t ordinal) noexcept {
        switch (ordinal) {
            case 120: interrupt_time = true; break;
            case 154: system_time = true; break;
            case 156: tick_count = true; break;
        }
    }
};

// Initialize registered data after mapping guest memory and before binding imports.
void InitializeKernelData();
void InitializeKernelPublicKey(bool retail_image);
// Start publication once the boot loader knows which clock data imports are bound.
void StartKernelClock(KernelClockImports imports);
// Standalone consumers without an import census publish all three clock values.
void InitKernelData();
extern uint32_t g_tick_count_va;
extern uint32_t g_launch_data_page_va;

}  // namespace kernel
