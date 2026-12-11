#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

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

// XeImageFileName names the running image on the disc device, terminator included.
inline constexpr char kImageDevice[] = "\\Device\\CdRom0";
inline constexpr size_t kImageFileNameBytes = 260;
// Initialize registered data after mapping guest memory and before binding imports.
// image_path is the image's path on the disc, backslash separated.
void InitializeKernelData(std::string_view image_path = "default.xbe");
void InitializeKernelPublicKey(bool retail_image);
// Start publication once the boot loader knows which clock data imports are bound.
// Replaces any preceding publisher. An empty import set stops publication.
void StartKernelClock(KernelClockImports imports);
// Stop and join before changing the guest memory backing or finishing shutdown.
void StopKernelClock();
// Standalone consumers without an import census publish all three clock values.
void InitKernelData();
extern uint32_t g_tick_count_va;
extern uint32_t g_launch_data_page_va;

}  // namespace kernel
