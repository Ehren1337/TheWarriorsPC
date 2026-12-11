// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/licenses/XboxXBERecomp/LICENSE for the accompanying notice.
#include "app/app.h"
#include "kernel/kernel.h"
#include "../runtime/core/input.h"

#include "../runtime/guest_kernel_start.h"
#include "../runtime/kernel_launch_state.h"
#include "../runtime/kernel_lifecycle.h"
#include "../runtime/kernel_thread.h"
#include "../runtime/xbe_kernel_image.h"
#include "../runtime/xdk/xnet.h"
#if defined(TEMP_RECOMP_SHARED_SHADER_ARCHIVE)
#include "d3d_shader_cache.h"
#endif

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace d3d { void StopGpuCallbacks(); void StopShaderPreparation(); }

// Disc path and executable name of every image the build recompiled from the disc, null terminated.
extern const char* const kDiscImages[];

namespace kernel {

namespace {

// The build's images come first: they name their disc folder, the game's own table only a file name.
// An image whose executable is missing (it did not build) stays refused and the title carries on.
std::span<const std::pair<const char*, const char*>> LaunchableImages() {
    static const auto images = [] {
        std::vector<std::pair<const char*, const char*>> list;
        for (const char* const* entry = kDiscImages; *entry; entry += 2) {
            std::error_code error;
            if (std::filesystem::is_regular_file(app::ExeDir() / (std::string(entry[1]) + ".exe"), error))
                list.emplace_back(entry[0], entry[1]);
        }
        list.insert(list.end(), app::kGame.images.begin(), app::kGame.images.end());
        return list;
    }();
    return images;
}

}  // namespace

KernelLifecycleServices GetKernelLifecycleServices() noexcept {
    return {
        app::kGame.name,
        LaunchableImages(),
        [] {
            xnet::CloseSockets();
            app::HandWindowOver();
            g_relaunching = true;
        },
        d3d::StopGpuCallbacks,
        d3d::StopShaderPreparation,
#if defined(TEMP_RECOMP_SHARED_SHADER_ARCHIVE)
        temp_d3d_shader_cache_maintain,
#else
        nullptr,
#endif
        input::StopPortPolling,
        app::Window,
    };
}

#if !defined(TEMP_RECOMP_LINK_KERNEL_IMAGE)
const xbe::RuntimeImage* g_image = nullptr;
static temp_recomp::XbeBootSession g_boot;

temp_recomp::XbeBootResult StartKernelImage(temp_recomp::XbeImageBytes bytes, uint32_t entry,
                                          const temp_recomp::XbeBootHost& host, void* context) {
    return g_boot.StartOwned(std::move(bytes), entry, host, context, &g_image);
}
#endif

bool Boot(std::vector<uint8_t> xbe, const std::string& xbe_name, const std::string& game_dir, const std::string& data_dir) {
    return BootOwnedImage(temp_recomp::XbeImageBytes(std::move(xbe)), xbe_name, game_dir, data_dir);
}

bool BootOwnedImage(temp_recomp::XbeImageBytes xbe, const std::string& xbe_name,
                    const std::string& game_dir, const std::string& data_dir) {
    PrepareGuestThreads(app::kGame.one_guest_processor);
    return StartGuestKernel(std::move(xbe), {X86EntryPoint, xbe_name, game_dir, data_dir,
                                            app::kGame.loaded, RestoreGuestLaunchState});
}

}  // namespace kernel

#if !defined(TEMP_RECOMP_LINK_GUEST_KERNEL_START)
#include "../runtime/guest_kernel_start.cpp"
#endif

#if !defined(TEMP_RECOMP_LINK_KERNEL_LAUNCH_STATE)
#include "../runtime/kernel_launch_state.cpp"
#endif

#if !defined(TEMP_RECOMP_LINK_KERNEL_LIFECYCLE)
#include "../runtime/kernel_lifecycle.cpp"
#endif
