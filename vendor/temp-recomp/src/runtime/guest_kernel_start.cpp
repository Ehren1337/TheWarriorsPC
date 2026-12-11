// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/licenses/XboxXBERecomp/LICENSE for the accompanying notice.
#include "guest_kernel_start.h"

#include "core/log.h"
#include "filesystem_services.h"
#include "guest_dispatch.h"
#include "guest_kernel_memory.h"
#include "guest_memory.h"
#include "kernel_boot_data.h"
#include "kernel_thread.h"
#include "xbe_kernel_image.h"

#include <utility>

namespace kernel {

uint8_t* g_base = nullptr;

bool StartGuestKernel(temp_recomp::XbeImageBytes image_bytes, GuestKernelStart setup) {
    if (sizeof(kImageDevice) + setup.image_name.size() >= kImageFileNameBytes) {
        LOGE("boot: the disc path %s is too long", setup.image_name.c_str());
        return false;
    }
    struct Startup {
        const GuestKernelStart& setup;
        KernelClockImports clocks;
        bool retail_image = false;
    } startup{setup, {}};
    static constexpr temp_recomp::XbeBootHost host{
        [](void*) {
            StopKernelClock();
            if (!mem::Init()) return false;
            g_base = mem::Base();
            return true;
        },
        [](void* context, const xbe::RuntimeImage& image) {
            static_cast<Startup*>(context)->retail_image = !image.debug;
            LOGI("boot: title %08X, entry %08X, %zu sections", image.title_id, image.entry, image.sections.size());
            for (const auto& library : image.libraries)
                LOGI("boot: library %-8s %u.%u.%u", library.name.c_str(), library.major, library.minor, library.build);
        },
        [](void*, uint32_t base, uint32_t bytes) -> std::span<uint8_t> {
            return mem::ReserveImage(base, bytes) ? std::span(g_base + base, bytes) : std::span<uint8_t>{};
        },
        [](void* context, const xbe::RuntimeImage&, size_t raw_bytes, size_t retained_bytes) {
            if (retained_bytes) LOGI("boot: retained XBE storage %zu bytes of %zu", retained_bytes, raw_bytes);
            const auto& setup = static_cast<Startup*>(context)->setup;
            if (setup.image_loaded) setup.image_loaded();
        },
        [](void* context) {
            InitializeKernelData(static_cast<Startup*>(context)->setup.image_name);
            InitializeKernelPublicKey(static_cast<Startup*>(context)->retail_image);
            dispatch::Init();
        },
        [](void* context, uint32_t ordinal) {
            const uint32_t data = DataAddress(ordinal);
            if (data) static_cast<Startup*>(context)->clocks.Observe(ordinal);
            const bool implemented = HasExport(ordinal);
            if (!implemented)
                LOGW("boot: kernel import %u (%s) has no implementation", ordinal, ExportName(ordinal));
            return temp_recomp::KernelImportBinding{data ? data : dispatch::KernelThunkAddress(ordinal), implemented};
        },
        [](void* context, uint32_t missing) {
            LOGI("boot: kernel imports resolved, %u missing", missing);
            const auto& startup = *static_cast<Startup*>(context);
            const auto& setup = startup.setup;
            MountDefaults(setup.game_directory, setup.data_directory, setup.image_name);
            if (!setup.restore_launch_state(setup.data_directory)) return false;
            StartKernelClock(startup.clocks);
            return true;
        },
        [](void*, uint32_t entry, uint32_t stack, uint32_t tls) {
            return LaunchGuestThread(stack, tls, 0, entry, 0, false);
        },
    };

    const auto result = StartKernelImage(std::move(image_bytes), setup.entry, host, &startup);
    using Status = temp_recomp::XbeBootStatus;
    switch (result.status) {
        case Status::Started:
            return true;
        case Status::MemoryUnavailable:
        case Status::LaunchStateFailed:
            break;
        case Status::InvalidImage:
            LOGE("boot: %s: %s", setup.image_name.c_str(), result.error.c_str());
            break;
        case Status::WrongEntry:
            LOGE("boot: %s entry %08X does not match the recompiled entry %08X, wrong executable",
                 setup.image_name.c_str(), result.code, setup.entry);
            break;
        case Status::InvalidThreadLayout:
            LOGE("boot: %s has an invalid entry thread stack or TLS size", setup.image_name.c_str());
            break;
        case Status::InvalidImports:
            LOGE("boot: %s has an unterminated or out-of-range kernel import table", setup.image_name.c_str());
            break;
        case Status::ThreadLaunchFailed:
            StopKernelClock();
            LOGE("boot: could not start the guest entry thread (%08X)", result.code);
            break;
    }
    return false;
}

}  // namespace kernel
