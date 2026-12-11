// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// The teardown behind D3DDevice_Release, for the 5849 library that keeps its own
// device record. Titles have the reference count inlined, clear the record after
// this and can create another device. The original releases the resources; the
// native owners of the hardware work stop first. Included after the tile owners.
#if TEMP_SOURCE_DEVICE_5849 && HAS_TEMP_D3DDeviceTeardown
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_D3DDeviceTeardown));

namespace d3d { namespace {
void RetireSourceDevice(std::unique_lock<temp_recomp::GuestRecursiveMutex>& lock, X86Context& ctx) {
    RequireNoPushRecording("device teardown");
    if (g_push_begin || g_im_prim || g_inline_callback_active || callback_service::CurrentDelivery())
        throw std::logic_error("Device teardown inside a draw or a GPU callback is unsupported");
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
    CompleteNativeGpuWork("device teardown");

    // The original first waits for the hardware to fetch and flip everything, and last frees the push buffer, the
    // fence report and its ring and turns the display off. Those have native owners, so it finds none of them.
    constexpr uint32_t push_base = 0x24, fence_ring = 0x48, fence_report = XDK_CDevice_FenceReport;
    constexpr uint32_t display = SourceDeviceRecord::display, flip_slots = display + 0x174;
    for (const uint32_t field : {kDevPush, push_base, fence_ring, fence_report, display, flip_slots, flip_slots + 12})
        SetDev(field, 0);
    // Destroying a resource waits for the time of its last use. All work is complete, and no fence can follow.
    struct Retired {
        Retired() { g_source_device_retired = true; }
        ~Retired() { g_source_device_retired = false; }
    } retired;
    const auto stack = ctx.esp;
    GUEST_ORIG(TEMP_D3DDeviceTeardown)(ctx, kernel::g_base);
    ctx.esp = stack;  // the HLE return pops once

    ReleaseNativeSourceFences();
    const auto tiles = NativeTileMemoryLayout();
    NativeTileMemoryHost tile_host;
    for (uint32_t slot = 0; slot < tiles.count; ++slot)
        xdk::DisableTileMemory(tiles, kDevice, kDevice + tiles.controller, slot, tile_host);
    ResetSourceDrawState();
    g_buffers.fill(0);
    g_depth = 0;
}
} } // namespace d3d

HLE_STDCALL(TEMP_D3DDeviceTeardown, 1) {
    using namespace d3d;
    std::unique_lock<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if (a[0] != kDevice || R32(kDevicePtr) != kDevice) throw std::invalid_argument("Teardown of an unknown device");
    RetireSourceDevice(lock, ctx);
    return 0;
}
#endif
