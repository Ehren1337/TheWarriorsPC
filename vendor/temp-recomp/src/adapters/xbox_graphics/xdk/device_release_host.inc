// Included at the end of the host D3D runtime after its owned state is defined.
#if TEMP_NATIVE_DEVICE_RELEASE_5849
#include "../../../../src/adapters/xbox_graphics/device_target_ownership.h"

namespace d3d {

bool NativeReleaseCanJoin() {
    return !g_native_device_callback_depth && !g_inline_callback_active && !callback_service::CurrentDelivery();
}

std::shared_future<void> NativeReleaseStopRefresh() {
    if (!g_backend || g_push_begin || g_im_prim)
        throw std::logic_error("Native device release requires a closed source command scope");
    return g_vertical_blank_worker.RequestStop();
}

auto NativeReleaseSealGpu() -> std::function<void()> {
    Walk(Dev(kDevPush));
    auto retirement = callback_service::BeginRetirement();
    if (!retirement.retiring) return {};
    return [retirement = std::move(retirement)] { callback_service::FinishRetirement(retirement); };
}

namespace {

struct DeviceTargetHost {
    static gpu::Backend* Backend() { return g_backend ? &*g_backend : nullptr; }
    static auto& Framebuffers() { return g_native_framebuffers; }
    static bool CanJoin() { return NativeReleaseCanJoin(); }
    static uint32_t ReadWord(uint32_t address) { return R32(address); }
    static auto ReadSurface(uint32_t resource) { return SurfaceOf(resource); }
    static void* Pointer(uint32_t address) { return HostPtr(address); }
    static bool CaptureReturnSurface(const gpu::Surface& source, gpu::Surface& surface) {
        return CaptureNativeReturnSurface(source, surface);
    }
    static bool CaptureRequiredSurface(const gpu::Surface& source, gpu::Surface& surface) {
        return xdk::NativeSurfaceSource{}.CaptureRequired(source, surface);
    }
};

temp_recomp::DeviceTargetOwnership<DeviceTargetHost> g_device_targets;

void RestoreNativeHeldFramebuffer(uint32_t resource, bool depth) {
    g_device_targets.RestoreNativeHeldFramebuffer(resource, depth, g_buffers, g_depth);
}

void RestoreMaterializedColor(uint32_t resource) {
    g_device_targets.RestoreMaterializedColor(resource, g_buffers, g_depth);
}

void TrackInlineTarget(gpu::Surface surface, bool depth) {
    g_device_targets.TrackInlineTarget(std::move(surface), depth);
}

void ReclaimReleasedTitleBackings() { g_device_targets.ReclaimReleasedTitleBackings(); }

}

void DisposeNativeDevice(X86Context& ctx) {
    if (g_walk != Dev(kDevPush)) throw std::logic_error("Native retire left pending source work");
    CompleteNativeGpuWork("device release");
    auto colors = std::span(g_buffers).first(g_buffer_count);
    g_device_targets.PreserveAfterIdle(colors, g_depth);

    temp_recomp::DropDeviceBindings5849(kNativeReleaseLayout, kDevice, kStreams, R32, W32,
        [&](uint32_t surface) { Release(ctx, surface); },
        [&](uint32_t resource) { GUEST_CALL(D3D_ResourceDestroy, ctx, {resource}); });
    for (auto header : colors) GUEST_CALL(D3DResource_Release, ctx, {header});
    if (g_depth) GUEST_CALL(D3DResource_Release, ctx, {g_depth});

    ReleaseNativeSourceFences();
    g_graphics_device.Retire();
    g_device_targets.FinishRetirement();
    for (auto& header : g_switch_texture_headers) {
        if (header) mem::FreeSystem(header);
        header = 0;
    }
    if (g_up_header) mem::FreeSystem(g_up_header);
    if (g_up_ring) mem::FreeContiguous(g_up_ring);
    if (g_scratch_push) mem::FreeContiguous(g_scratch_push);
    g_up_header = g_up_ring = g_up_pos = 0;
    std::fill(std::begin(g_up_fence), std::end(g_up_fence), 0u);
    g_scratch_push = g_scratch_size = g_walk = 0;
    g_buffers.fill(0);
    g_depth = 0;
    g_state_data = gpu::State{}; g_native_draw_state.InvalidatePublication();
    g_native_projection_ready = false;
}

} // namespace d3d

X86_EXTERN_FUNC(GUEST_ORIG(D3D_ResourceDestroy));
X86_FUNC(GUEST(D3D_ResourceDestroy)) {
    using namespace d3d;
    const uint32_t resource = kernel::R32(ctx.esp + 4);
    std::lock_guard lock(g_lock);
    g_device_targets.DestroyResource(resource, g_native_device_release.Published(),
        [&] { GUEST_ORIG(D3D_ResourceDestroy)(ctx, base); },
        [&] { GUEST_CALL(D3D_ResourceUnregister, ctx, {resource}); },
        [&] { kernel::Return(ctx, ctx.eax, 1); });
}
#endif
