// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/xbox-xbe-recomp/LICENSE for the accompanying notice.
#include "app/app.h"
#include "kernel/kernel.h"

#include "../runtime/guest_kernel_start.h"
#include "../runtime/kernel_launch_state.h"
#include "../runtime/kernel_lifecycle.h"
#include "../runtime/xbe_kernel_image.h"
#include "../runtime/xdk/xnet.h"
#if defined(TEMP_RECOMP_SHARED_SHADER_ARCHIVE)
#include "d3d_shader_cache.h"
#endif

#include <utility>

namespace d3d { void StopGpuCallbacks(); void StopShaderPreparation(); }

namespace kernel {

KernelLifecycleServices GetKernelLifecycleServices() noexcept {
    return {
        app::kGame.name,
        app::kGame.images,
        [] {
            xnet::CloseSockets();
            g_relaunching = true;
        },
        d3d::StopGpuCallbacks,
        d3d::StopShaderPreparation,
#if defined(TEMP_RECOMP_SHARED_SHADER_ARCHIVE)
        temp_d3d_shader_cache_maintain,
#else
        nullptr,
#endif
    };
}

#if !defined(TEMP_RECOMP_LINK_KERNEL_IMAGE)
const xbe::RuntimeImage* g_image = nullptr;
static temp_recomp::XbeBootSession g_boot;

temp_recomp::XbeBootResult StartKernelImage(std::vector<uint8_t>&& bytes, uint32_t entry,
                                          const temp_recomp::XbeBootHost& host, void* context) {
    return g_boot.Start(std::move(bytes), entry, host, context, &g_image);
}
#endif

bool Boot(std::vector<uint8_t> xbe, const std::string& xbe_name, const std::string& game_dir, const std::string& data_dir) {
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
