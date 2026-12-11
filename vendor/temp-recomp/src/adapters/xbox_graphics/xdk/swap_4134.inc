// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Included by d3d8.cpp. The library's Swap keeps its fences, counts and buffer
// rotation; the picture it hands to the display is then at the front surface.
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_Swap));

namespace {
void PresentFrontBuffer(bool progress = false) {
    g_front_buffer_drawn = false;
    g_front_buffer_shown = std::chrono::steady_clock::now();
    g_presents++;
    // The kept display (AvGetSavedDataAddress) is the library's: its Swap frees it at the first frame after a mode
    // change, and PersistDisplay keeps a new one.
    ApplyPendingGamma();
    if (g_backend && progress) {
        g_backend->PresentProgress(SurfaceOf(Dev(kDevFrontBuffer)));
    } else if (g_backend) {
        if (!NativeDisplayPacing()) app::Pace();
        g_backend->Present(SurfaceOf(Dev(kDevFrontBuffer)));
    } else app::Pace();
}

// Loading animations draw into the buffer on the screen and wait for the GPU, with no swap. Called after such a wait;
// the picture goes out once per refresh, and work between two refreshes does not wait for the display.
void ShowDrawnFrontBuffer() {
    if (!g_front_buffer_drawn || std::chrono::steady_clock::now() - g_front_buffer_shown < std::chrono::milliseconds(16))
        return;
    Walk(Dev(kDevPush));
    PresentFrontBuffer(true);
    g_front_buffer_drawn = Dev(kDevRenderTarget) == Dev(kDevFrontBuffer);
}

// The caller holds the graphics lock and has walked earlier commands.
uint32_t SwapSourceDevice(X86Context& ctx, uint32_t flags) {
    g_front_buffer_drawn = false;  // the swap below presents
    const auto count = InvokeDeviceCpu3925(ctx, GUEST_ORIG(D3DDevice_Swap), SOURCE_STACK_ARGS(D3DDevice_Swap, 1),
        [] { CaptureTargets3925(); CaptureDeviceCpu3925(); });
    if (flags && !(flags & 4)) return count;  // only drew into the back buffer, the swap is still to come
    PresentFrontBuffer();
    return count;
}
} // namespace
