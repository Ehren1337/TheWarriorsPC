// The host adapter uses the normal generated guest ABI.
#if TEMP_NATIVE_DEVICE_RELEASE_5849
namespace d3d {
constexpr temp_recomp::DeviceReleaseLayout5849 kNativeReleaseLayout{
    XDK_CDevice_ReferenceCount, XDK_CDevice_Size, XDK_CDevice_Time,
    XDK_CDevice_RenderTarget, XDK_CDevice_Depth, XDK_CDevice_IndexBuffer,
    XDK_CDevice_Textures, XDK_CDevice_Palettes, XDK_Stream_Size, XDK_Stream_Buffer,
};
static_assert(kNativeReleaseLayout.Valid());
temp_recomp::DeviceRelease5849 g_native_device_release;

bool NativeReleaseCanJoin();
std::shared_future<void> NativeReleaseStopRefresh();
auto NativeReleaseSealGpu() -> std::function<void()>;
void DisposeNativeDevice(X86Context& ctx);

static void FinishDeviceRetirement(std::unique_lock<temp_recomp::GuestRecursiveMutex>& lock, X86Context& ctx) {
    g_native_device_release.FinishRetirement(lock, kNativeReleaseLayout, kDevice, kDevicePtr,
        kernel::R32, kernel::W32, NativeReleaseStopRefresh, NativeReleaseSealGpu,
        [&] { DisposeNativeDevice(ctx); });
}

static void RetireDeviceFromCallback(X86Context& cleanup) {
    try {
        std::unique_lock<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        FinishDeviceRetirement(lock, cleanup);
        return;
    } catch (const kernel::ShutdownCancellation&) {
        if (kernel::ShutdownRequested()) return;
        LOGE("Unexpected graphics device retirement cancellation");
    } catch (const std::exception& error) {
        LOGE("Graphics device retirement failed: %s", error.what());
    } catch (...) {
        LOGE("Graphics device retirement failed");
    }
    kernel::Shutdown(1);
}
}

HLE_STDCALL(D3DDevice_Release, 0) {
    std::unique_lock<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    const auto remaining = g_native_device_release.BeginRelease(
        lock, kNativeReleaseLayout, kDevice, kDevicePtr, kernel::R32, kernel::W32);
    if (remaining) return remaining;
    if (NativeReleaseCanJoin()) {
        FinishDeviceRetirement(lock, ctx);
        return 0;
    }
    try {
        (void)kernel::StartManagedHostThread("graphics device retirement", RetireDeviceFromCallback);
    } catch (...) {
        g_native_device_release.RestoreLastReference(kNativeReleaseLayout, kDevice, kernel::W32);
        throw;
    }
    return 0;
}
#elif XDK_VertexShader_RecordVersion != 3925  // the older library's release is in device_release_3925.inc
HLE_STDCALL(D3DDevice_Release, 0) {
#if XDK_VertexShader_RecordVersion == 4134 && defined(XDK_CDevice_ReferenceCount)
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    const uint32_t references = Dev(XDK_CDevice_ReferenceCount);
    if (references > 1) {
        SetDev(XDK_CDevice_ReferenceCount, references - 1);
        return references - 1;
    }
#endif
    throw std::runtime_error("D3DDevice::Release requires recognized Xbox device ownership bindings");
}
#endif
