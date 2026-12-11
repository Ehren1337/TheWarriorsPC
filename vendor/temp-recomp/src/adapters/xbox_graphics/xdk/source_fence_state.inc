// Included by d3d8.cpp. Bind source addresses, queue observation, and guest calls.
namespace {

void PublishNativeSourcePassed() {
    const auto layout = xdk::SourceFenceLayout(XDK_VertexShader_RecordVersion, XDK_CDevice_Size,
                                                XDK_CDevice_Time, kDevPush, kDevThreshold, XDK_CDevice_FenceReport);
    temp_recomp::PublishSourceFencePassed(layout, g_source_report, g_source_fences, Dev, W32);
}

void CompleteNativeSourcePublication(const xdk::SourcePublicationDependency& dependency) {
    temp_recomp::CompleteSourceFencePublication(dependency, g_visibility_reports, g_backend,
                                                PublishNativeVisibilityReport);
}

void PollNativeSourceFences() {
    temp_recomp::PollSourceFenceRuntime(g_source_report, g_source_fences, g_backend,
                                       PollNativeVisibilityReports, PublishNativeSourcePassed);
}

void WaitNativeSourceTime(X86Context& ctx, uint32_t stamp) {
    temp_recomp::WaitSourceFenceRuntime(stamp, XDK_CDevice_Time, g_source_report, g_source_fences, g_backend,
        [] { Walk(Dev(kDevPush)); }, PollNativeSourceFences, Dev,
        [] { return xdk::SourceFenceLayout(XDK_VertexShader_RecordVersion, XDK_CDevice_Size,
                                           XDK_CDevice_Time, kDevPush, kDevThreshold, XDK_CDevice_FenceReport); },
        [&] {
#if HAS_D3D_SetFence
            GUEST_CALL(D3D_SetFence, ctx, {0});
#else
            throw std::logic_error("Source current-time fence producer unavailable");
#endif
        },
        CompleteNativeSourcePublication, PublishNativeSourcePassed);
}

void ReleaseNativeSourceFences() {
    OwnedNativeReturnRelease owned_release; // Covers failure before the explicit release.
    temp_recomp::ReleaseSourceFenceRuntime(g_source_report, g_source_segments, g_source_fences, g_backend,
        [] { Walk(Dev(kDevPush)); }, DrainNativeVisibilityReports,
        CompleteNativeSourcePublication, ReleaseOwnedNativeReturns);
}

void InitializeNativeSourceFences(X86Context& ctx, PendingSourceFenceStorage& storage) {
    const auto layout = xdk::SourceFenceLayout(XDK_VertexShader_RecordVersion, XDK_CDevice_Size,
                                                XDK_CDevice_Time, kDevPush, kDevThreshold, XDK_CDevice_FenceReport);
    temp_recomp::AdoptSourceFenceStorage(layout, XDK_CDevice_Time, g_scratch_push, g_scratch_size,
        g_backend, storage, g_source_report, g_source_segments, g_source_fences,
        [](uint32_t address) { return HostPtr(address); }, SetDev, W32);
#if HAS_D3D_SetFence
    // Original CreateDevice submits an initial fence and waits before returning.
    const auto initial = GUEST_CALL(D3D_SetFence, ctx, {0});
    WaitNativeSourceTime(ctx, initial);
#else
    throw std::logic_error("Required original source fence producer unavailable");
#endif
}

void InitializeNativeSourceFences(X86Context& ctx) {
    const auto layout = xdk::SourceFenceLayout(XDK_VertexShader_RecordVersion, XDK_CDevice_Size,
                                                XDK_CDevice_Time, kDevPush, kDevThreshold, XDK_CDevice_FenceReport);
    PendingSourceFenceStorage storage;
    if (!storage.Allocate(layout)) throw std::bad_alloc();
    InitializeNativeSourceFences(ctx, storage);
}

} // namespace
