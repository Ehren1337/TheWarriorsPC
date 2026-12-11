// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Device creation and target packets of the libraries after 3925 that keep their
// own device record: 4134 and the link time generated 5849. The library's own code
// creates the frame buffers; addresses come only from recognition.
#if TEMP_LATER_SOURCE_DEVICE
#include "../../../../src/adapters/xbox_graphics/cpu_surface_binding_4134.h"

// The record offsets CreateDevice itself writes, D3DDevice_SetSwapCallback's flag aside.
#if TEMP_SOURCE_DEVICE_5849
// The 5849 record fields; 5455 keeps them lower in a shorter record. The display driver record keeps its layout.
struct SourceDeviceRecord {
    static constexpr uint32_t bytes = XDK_CDevice_Size, buffer_count = XDK_CDevice_BufferCount;
    static constexpr uint32_t auto_depth = XDK_CDevice_AutoDepth;
    static constexpr uint32_t back_buffer = XDK_CDevice_BackBuffer, front_buffer = XDK_CDevice_FrontBuffer;
    static constexpr uint32_t register_base = XDK_CDevice_RegisterBase;
    static constexpr uint32_t reference_count = XDK_CDevice_ReferenceCount;
    static constexpr uint32_t setting = XDK_CDevice_MultiSampleType;  // logged
    static constexpr const char* setting_name = "multisample";
    static constexpr uint32_t display = XDK_CDevice_TileController, gamma_ramps = display + 0x1dc;
    static constexpr uint32_t gamma_pending = display + 0x7dc;
    static constexpr uint32_t registers = 0xfd000000, dirty = XDK_DirtyFlags_DeviceInit;
};
static_assert(SourceDeviceRecord::gamma_ramps == XDK_CDevice_GammaRamps &&
              SourceDeviceRecord::gamma_pending == XDK_CDevice_GammaPending);
#else
// 4134 and 4361: 4361 moves the register base, the reference count and the display driver's gamma fields.
struct SourceDeviceRecord {
    static constexpr uint32_t bytes = XDK_CDevice_Size, buffer_count = XDK_CDevice_BufferCount;
    static constexpr uint32_t auto_depth = XDK_CDevice_AutoDepth;
    static constexpr uint32_t back_buffer = XDK_CDevice_BackBuffer, front_buffer = XDK_CDevice_FrontBuffer;
    static constexpr uint32_t register_base = XDK_CDevice_RegisterBase;
    static constexpr uint32_t reference_count = XDK_CDevice_ReferenceCount;
    static constexpr uint32_t setting = 0x2064;  // logged: the presentation interval
    static constexpr const char* setting_name = "interval";
    static constexpr uint32_t display = XDK_CDevice_TileController, gamma_ramps = XDK_CDevice_GammaRamps;
    static constexpr uint32_t gamma_pending = XDK_CDevice_GammaPending;
    static constexpr uint32_t registers = 0xfd000000, dirty = XDK_DirtyFlags_DeviceInit;
};
static_assert(SourceDeviceRecord::bytes == 0x2ae0 && SourceDeviceRecord::buffer_count != xdk::kUnknown &&
              SourceDeviceRecord::auto_depth != xdk::kUnknown && SourceDeviceRecord::register_base != xdk::kUnknown &&
              SourceDeviceRecord::reference_count != xdk::kUnknown && SourceDeviceRecord::gamma_ramps != xdk::kUnknown &&
              SourceDeviceRecord::gamma_pending != xdk::kUnknown && SourceDeviceRecord::dirty != xdk::kUnknown,
              "the 4134 device record needs its reviewed layout");
#endif

namespace d3d { namespace {

bool TryCpuTargetBinding4134(uint32_t head, uint32_t source, uint32_t words, bool active) {
    const xdk::CpuTargetMemory4134 memory{kDevice, kDevicePtr, kDevRenderTarget, kDevDepth,
        SYM(D3D_TextureFormatTable), mem::kPhysicalSize, mem::kKernelDataSize};
    return xdk::ConsumeCpuTargetWord4134(g_state_data, g_compat_simple, g_raw_color_layout_changed, memory,
        head, source, words, active, g_raw_color_dma_changed, target_call3925, [] { return TargetGuestMemory3925{}; });
}

// Takes the frame buffers the library's own code made, at CreateDevice and at Reset, and the frame they are for.
gpu::Surface AdoptSourceFramebuffers(uint32_t width, uint32_t height) {
    using Record = SourceDeviceRecord;
    const auto count = std::min<uint32_t>(Dev(Record::buffer_count), uint32_t(g_buffers.size()));
    if (count < 2) throw std::invalid_argument("Unsupported number of frame buffers");
    g_buffer_count = count;
    // The record lists the back buffer first and the scanned out surface second.
    g_buffers[1] = Dev(XDK_CDevice_BackBuffer);
    g_buffers[0] = Dev(XDK_CDevice_FrontBuffer);
    if (g_buffer_count > 2) g_buffers[2] = Dev(XDK_CDevice_FrontBuffer + 4);
    g_depth = Dev(Record::auto_depth);
    g_frame_w = width;
    g_frame_h = height;
    const auto front = SurfaceOf(g_buffers[0]);
    g_scanout_format = (front.format >> 8) & 255;
    g_framebuffer_mode.Publish(width, height, g_scanout_format);
    return front;
}

uint32_t CreateSourceDevice(X86Context& ctx, uint32_t behavior, uint32_t parameters, uint32_t output) {
    XDK_REQUIRE("source device", XDK_DATA(D3D_FvfShader),
        XDK_DATA(D3D_TextureFormatTable), XDK_DATA(D3D_DirtyFlags), XDK_DATA(TEMP_D3DDisplayConfig),
        XDK_DATA(TEMP_D3DFramebufferInit), XDK_DATA(D3DDevice_SetVertexShader), XDK_DATA(D3DDevice_SetRenderTarget),
        XDK_DATA(D3DDevice_SetShaderConstantMode), XDK_DATA(D3DDevice_SetViewport), XDK_DATA(D3DDevice_SetTile),
        XDK_DATA(D3D_InitDefaultState));
#if TEMP_SOURCE_DEVICE_5849
    XDK_REQUIRE("source device", XDK_DATA(D3D_VertexInputShader), XDK_KEY(DirtyFlags_DeviceInit));
#else
    XDK_REQUIRE("source device", XDK_DATA(D3D_pDeviceShadow));
#endif
    using Record = SourceDeviceRecord;
    static_assert(XDK_CDevice_Size == Record::bytes && XDK_CDevice_BackBuffer == Record::back_buffer &&
                  XDK_CDevice_FrontBuffer == Record::front_buffer && XDK_CDevice_TileController == Record::display);
    const auto present = [&] {
        std::array<uint32_t, 13> words;
        mem::BackingLease lease;
        if (!lease.Contains(parameters, sizeof(words)) || !lease.Contains(kDevice, Record::bytes))
            throw std::invalid_argument("Unmapped native device inputs");
        std::memcpy(words.data(), HostPtr(parameters), sizeof(words));
        return words;
    }();
    const std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    const auto width = present[0] ? present[0] : 640, height = present[1] ? present[1] : 480;
    if (!EnsureNativeBackend(width, height)) return kD3dNotAvailable;

    ReleaseNativeSourceFences();
    g_native_projection_ready = false;
    std::memset(HostPtr(kDevice), 0, Record::bytes);
    // The display driver's ramps start as the identity.
    for (uint32_t i = 0; i < 2 * 768; ++i)
        static_cast<uint8_t*>(HostPtr(kDevice + Record::gamma_ramps))[i] = uint8_t(i);
    W32(kDevicePtr, kDevice);
#if !TEMP_SOURCE_DEVICE_5849
    W32(SYM(D3D_pDeviceShadow), kDevice);
#endif
    SetDev(Record::reference_count, 1);
    SetDev(XDK_CDevice_Flags, behavior & 0x10);
    SetDev(Record::register_base, Record::registers);
    SetDev(Record::display, Record::registers);
    W32(kDirtyFlags, R32(kDirtyFlags) | Record::dirty);

    g_frame_w = width;
    g_frame_h = height;
    ResetSourceDrawState();
    ScratchPush();
    InitializeNativeSourceFences(ctx);
    GUEST_CALL(D3DDevice_SetShaderConstantMode, ctx, {0});

    if (const uint32_t result = GUEST_CALL(TEMP_D3DFramebufferInit, ctx, {kDevice, parameters}); int32_t(result) < 0) {
        LOGE("d3d: the library could not create its frame buffers, %08X", result);
        ReleaseNativeSourceFences();
        return result;
    }
    const auto front = AdoptSourceFramebuffers(width, height);
    GUEST_CALL(TEMP_D3DDisplayConfig, ctx, {kDevice + Record::display, present[0], present[1], present[11], present[10],
                                            present[2], present[12], ((front.size >> 24) + 1) * 64});

    SetDev(XDK_CDevice_VertexShader, SYM(D3D_FvfShader));
#if TEMP_SOURCE_DEVICE_5849
    // What SetRenderTarget sends before there is a depth surface; 4928 keeps no depth pitch.
    if constexpr (XDK_CDevice_DepthPitch != xdk::kUnknown) SetDev(XDK_CDevice_DepthPitch, 64);
    // The execution mode is sent when the new shader differs from the last one, so the first selection must,
    // where the library's own init makes it (not 4928's).
    if constexpr (XDK_DeviceInit_ExecutionModeShader != 0) GUEST_CALL(D3DDevice_SetVertexShader, ctx, {4});
#endif
    GUEST_CALL(D3DDevice_SetVertexShader, ctx, {2});
#if TEMP_SOURCE_DEVICE_5849
    W32(SYM(D3D_VertexInputShader) + 4, 0x10);  // the record for input tables runs a program
#endif
    GUEST_CALL(D3DDevice_SetRenderTarget, ctx, {g_buffers[1], g_depth});
    ApplyDefaultStates(ctx);
    CaptureDeviceCpu3925();
    GUEST_CALL(D3DDevice_Clear, ctx, {0, 0, 3, 0, 0x3f800000, 0});
    // FullScreen_PresentationInterval: without D3DPRESENT_INTERVAL_IMMEDIATE a swap is shown at the next blank
    temp_recomp::TitleDisplayPhase().ShowsAtBlank(!(present[12] & 0x80000000u));
    InitializeVerticalBlank();
    if (output) W32(output, kDevice);
    LOGI("d3d: CreateDevice %ux%u, source record, format %X buffers %u depth %u %s %X flags %X swap effect %X interval %X",
         width, height, present[2], g_buffer_count, unsigned(g_depth != 0), Record::setting_name, Dev(Record::setting), present[10],
         present[5], present[12]);
    return 0;
}

} } // namespace d3d
#endif
