// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Push buffers the title records itself, for the 5849 library that keeps its own
// device record. The original code records them; the walker reads only the
// library's main stream, so a run has the original copy the commands into it.
#if TEMP_SOURCE_DEVICE_5849

namespace d3d { namespace {
// The library routes every command into the title's buffer between Begin and End.
constexpr uint32_t kRecordingPush = 4;
void RequireNoPushRecording(const char* operation) {
    if (!(Dev(XDK_CDevice_Flags) & kRecordingPush)) return;
    LOGE("d3d: %s inside a recorded push buffer is unsupported", operation);
    throw std::logic_error("Native operation inside a recorded push buffer");
}
} } // namespace d3d

#if HAS_D3DDevice_BeginPushBuffer && HAS_D3DDevice_EndPushBuffer
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_BeginPushBuffer));
HLE_STDCALL(D3DDevice_BeginPushBuffer, 1) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNoPushRecording("BeginPushBuffer");
    return InvokeDeviceCpu3925(ctx, GUEST_ORIG(D3DDevice_BeginPushBuffer),
                               SOURCE_STACK_ARGS(D3DDevice_BeginPushBuffer, 1), [] {});
}
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_EndPushBuffer));
HLE_STDCALL(D3DDevice_EndPushBuffer, 0) {
    return InvokeDeviceCpu3925(ctx, GUEST_ORIG(D3DDevice_EndPushBuffer), 0, [] { CaptureDeviceCpu3925(); });
}
#endif

#if HAS_D3DDevice_RunPushBuffer
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_RunPushBuffer));
HLE_STDCALL(D3DDevice_RunPushBuffer, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNoPushRecording("RunPushBuffer");
    const uint32_t buffer = a[0], fixup = a[1];
    // D3DPushBuffer and D3DFixup: data; the fixup's current run and where the next one starts; their bytes.
    const uint32_t data = R32(buffer + 4), bytes = R32(buffer + 12), capacity = R32(buffer + 16);
    if (data & 3 || bytes < 4 || bytes & 3 || bytes > capacity) throw std::invalid_argument("Push buffer extent");
    auto* const words = static_cast<uint32_t*>(HostPtr(data));
    if (fixup) {
        // The hardware stops at the buffer for this. All earlier commands are already read here.
        const uint32_t run = R32(fixup + 12), end = R32(fixup + 20);
        if (run > end) throw std::invalid_argument("Push buffer fixup extent");
        xdk::ApplyPushBufferFixup({static_cast<const uint8_t*>(HostPtr(R32(fixup + 4) + run)), end - run},
                                  {reinterpret_cast<uint8_t*>(words), bytes});
    }
    // The original jumps into the recorded commands. For a buffer that has the top bit of its resource word set it
    // copies them into its own stream, so it gets them in such buffers. The last word is its jump back.
    constexpr uint32_t run_bytes = 0x10000, header_bytes = 32;
    static uint32_t copied = 0;
    static std::vector<uint32_t> scratch;
    if (!copied && !(copied = mem::AllocSystem(header_bytes + run_bytes))) throw std::bad_alloc();
    xdk::ReplayPushBuffer({words, bytes / 4 - 1}, data & 0x0fffffff, run_bytes / 4, scratch,
                          [&](std::span<const uint32_t> commands) {
        W32(copied, 0x80000001u);
        W32(copied + 4, copied + header_bytes);
        W32(copied + 8, 0);
        W32(copied + 12, uint32_t(commands.size_bytes()) + 4);
        std::memcpy(HostPtr(copied + header_bytes), commands.data(), commands.size_bytes());
        W32(ctx.esp + 4, copied);
        W32(ctx.esp + 8, 0);
        InvokeDeviceCpu3925(ctx, GUEST_ORIG(D3DDevice_RunPushBuffer), SOURCE_STACK_ARGS(D3DDevice_RunPushBuffer, 2),
                            [] {});
    });
    return 0;
}
#endif
#endif
