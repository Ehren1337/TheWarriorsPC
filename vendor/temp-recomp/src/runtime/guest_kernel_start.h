// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/licenses/XboxXBERecomp/LICENSE for the accompanying notice.
#pragma once

#include "../storage/xbe_image_bytes.h"

#include <cstdint>
#include <string>

namespace kernel {

struct GuestKernelStart {
    uint32_t entry;
    const std::string& image_name;  // path on the disc, backslash separated
    const std::string& game_directory;
    const std::string& data_directory;
    void (*image_loaded)();
    bool (&restore_launch_state)(const std::string& data_directory);
};

// Starts the entry thread only after mapping the XBE, binding its imports,
// mounting Xbox drives, and successfully restoring the host launch state.
bool StartGuestKernel(temp_recomp::XbeImageBytes image, GuestKernelStart setup);

}  // namespace kernel
