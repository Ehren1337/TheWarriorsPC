// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/xbox-xbe-recomp/LICENSE for the accompanying notice.
#pragma once

#include "kernel_firmware_host.h"

#include <atomic>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace kernel {

struct KernelLifecycleServices {
    const wchar_t* game_name;
    std::span<const std::pair<const char*, const char*>> images;
    void (*release_ports)();
    void (*stop_gpu_callbacks)();
    void (*stop_shader_preparation)();
    unsigned (*maintain_shader_archive)();
};

// Provided by the host adapter. The game name and image table outlive calls.
KernelLifecycleServices GetKernelLifecycleServices() noexcept;
// Boots the generated image through the Xbox host adapter.
bool Boot(std::vector<uint8_t> xbe, const std::string& xbe_name,
          const std::string& game_dir, const std::string& data_dir);
// The outgoing host keeps its window until the replacement has presented.
std::wstring HandoverEvent(unsigned long process);
inline std::atomic<bool> g_relaunching{false};

}  // namespace kernel
