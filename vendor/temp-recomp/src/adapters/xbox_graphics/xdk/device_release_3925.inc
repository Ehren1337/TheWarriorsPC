// Older library (3925) device release. Included at the end of the host D3D runtime, after the tile owners.
// The original kicks the push buffer off and waits for the GPU through its registers, then shuts the
// display controller down. Here the native owners of that work stop instead: refresh, presentation,
// GPU work and source fences, then the tiles. A following Direct3D_CreateDevice starts them again.
#if XDK_VertexShader_RecordVersion == 3925
#include "../../../../src/adapters/xbox_graphics/device_release_3925.h"

namespace d3d {
namespace {

// The original returns the framebuffer tiles with SetTile(slot, NULL).
struct FramebufferRelease3925 {
    X86Context& ctx;
    void SetTile(uint32_t slot, const std::array<uint32_t, 6>&) { GUEST_CALL(D3DDevice_SetTile, ctx, {slot, 0}); }
    static uint32_t Read(uint32_t address) { return R32(address); }
    static void Write(uint32_t address, uint32_t value) { W32(address, value); }
    static void Free(uint32_t allocation) { mem::FreeContiguous(allocation); }
};

#if HAS_TEMP_D3DResourceDestroy && HAS_TEMP_LocalFree
constexpr bool kDestroysResources3925 = true;
void DestroyResource3925(X86Context& ctx, uint32_t resource) {
    kernel::CallGuest(ctx, SYM(TEMP_D3DResourceDestroy), {resource});
}
void FreeLights3925(X86Context& ctx, uint32_t lights) { kernel::CallGuest(ctx, SYM(TEMP_LocalFree), {lights}); }
#else
constexpr bool kDestroysResources3925 = false;
void DestroyResource3925(X86Context&, uint32_t) {}
void FreeLights3925(X86Context&, uint32_t) {}
#endif

void RetireDevice3925(std::unique_lock<temp_recomp::GuestRecursiveMutex>& lock, X86Context& ctx) {
    using Layout = temp_recomp::DeviceReleaseLayout3925;
    if (g_push_begin || g_im_prim || g_inline_callback_active || callback_service::CurrentDelivery())
        throw std::logic_error("Older device release inside a draw or a GPU callback is unsupported");
    // Everything the release changes in title memory is decided before anything stops.
    const auto plan = temp_recomp::PlanDeviceRetirement3925(kDevice, kStreams, kernel::R32);
    if (!kDestroysResources3925 && (!plan.destroy.empty() || plan.lights))
        throw std::runtime_error("Older device release would free a resource or the light table, and this title's "
                                 "library routines for that are not recognized");
    Walk(Dev(kDevPush));
    // A refresh callback can be waiting for the graphics lock.
    if (auto refresh = g_vertical_blank_worker.RequestStop(); refresh.valid()) {
        lock.unlock();
        try {
            refresh.get();
        } catch (...) {
            lock.lock();
            throw;
        }
        lock.lock();
    }
    ReleaseSourcePresentation3925();
    CompleteNativeGpuWork("older device release");
    for (const auto& [address, value] : plan.writes) W32(address, value);
    // Their original routines wait on the resource's time, which needs the device and its fences.
    for (const uint32_t resource : plan.destroy) DestroyResource3925(ctx, resource);
    ReleaseNativeSourceFences();

    for (const uint32_t allocation : plan.contiguous) mem::FreeContiguous(allocation);
    if (plan.lights) FreeLights3925(ctx, plan.lights);
    FramebufferRelease3925 framebuffer{ctx};
    xdk::ReleaseFramebufferStorage3925(kDevice, framebuffer);
    const auto tiles = NativeTileMemoryLayout();
    NativeTileMemoryHost tile_host;
    for (uint32_t slot = 0; slot < tiles.count; ++slot)
        xdk::DisableTileMemory(tiles, kDevice, kDevice + tiles.controller, slot, tile_host);

    for (uint32_t offset = 0; offset < Layout::streams * Layout::stream_bytes; offset += 4) W32(kStreams + offset, 0);
    W32(kDevicePtr, 0);
    W32(SYM(D3D_pDeviceShadow), 0);
    for (uint32_t offset = 0; offset < Layout::bytes; offset += 4) W32(kDevice + offset, 0);
    g_buffers.fill(0);
    g_depth = 0;
    g_native_projection_ready = false;
}

}  // namespace
}  // namespace d3d

HLE_STDCALL(D3DDevice_Release, 0) {
    using namespace d3d;
    std::unique_lock<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    const uint32_t left = temp_recomp::DropDeviceReference3925(kDevice, kDevicePtr, kernel::R32, kernel::W32);
    if (!left) RetireDevice3925(lock, ctx);
    return left;
}
#endif
