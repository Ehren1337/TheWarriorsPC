// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/xbox-xbe-recomp/LICENSE for the accompanying notice.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace kernel {

struct GuestKernelStart {
    uint32_t entry;
    const std::string& image_name;
    const std::string& game_directory;
    const std::string& data_directory;
    void (*image_loaded)();
    bool (&restore_launch_state)(const std::string& data_directory);
};

// Starts the entry thread only after mapping the XBE, binding its imports,
// mounting Xbox drives, and successfully restoring the host launch state.
bool StartGuestKernel(std::vector<uint8_t>&& image, GuestKernelStart setup);

}  // namespace kernel
