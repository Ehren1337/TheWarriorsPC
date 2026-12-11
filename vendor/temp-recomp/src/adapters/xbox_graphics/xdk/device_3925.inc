// Shared adapter for libraries that keep their own device record. Source addresses come only from recognition.
#if TEMP_SOURCE_DEVICE
#include "../../../../src/adapters/xbox_graphics/cpu_surface_binding_3925.h"
#include "../../../../src/adapters/xbox_graphics/device_create_3925.h"
#include "xdk/stream_binding_3925.h"
#include "xdk/lighting_record_3925.h"
namespace d3d { namespace {
bool target_call3925=false;
struct TargetCall3925 {bool prior=target_call3925;TargetCall3925(){target_call3925=true;}~TargetCall3925(){target_call3925=prior;}};
// The title drew into the buffer being scanned out since the last presentation.
bool g_front_buffer_drawn = false;
void CaptureTargets3925(){
    if (kDevFrontBuffer != xdk::kUnknown && Dev(kDevRenderTarget) && Dev(kDevRenderTarget) == Dev(kDevFrontBuffer))
        g_front_buffer_drawn = true;
    xdk::CaptureCpuTargets3925(g_state_data, g_raw_color_layout_changed, kDevRenderTarget, kDevDepth,
        [](uint32_t offset) { return SurfaceOf(Dev(offset)); });
}
struct TargetGuestMemory3925 {
    mem::BackingLease lease;
    bool Contains(uint32_t address, uint32_t bytes) { return lease.Contains(address, bytes); }
    bool ContainsPhysical(uint32_t address, uint32_t bytes) {
        return Contains(mem::VirtualFromPhysical(address), bytes);
    }
    static uint32_t ReadWord(uint32_t address) { return R32(address); }
    static uint8_t ReadByte(uint32_t address) { return *static_cast<const uint8_t*>(HostPtr(address)); }
    static gpu::Surface ReadSurface(uint32_t header) { return SurfaceOf(header); }
};

#if XDK_VertexShader_RecordVersion == 3925
bool TryCpuTargetBinding3925(uint32_t head,uint32_t source,uint32_t words,bool active){
    const xdk::CpuTargetMemory3925 memory{kDevice, kDevicePtr, SYM(D3D_TextureFormatTable), kRenderState,
        mem::kPhysicalSize, mem::kKernelDataSize};
    return xdk::ConsumeCpuTargetPacket3925(g_state_data, g_compat_simple, g_raw_color_layout_changed, memory,
        head, source, words, active, g_raw_color_dma_changed, target_call3925, [] { return TargetGuestMemory3925{}; });
}
#endif

void CaptureStreamCpu3925(uint32_t index){
    XDK_REQUIRE("older native stream binding",XDK_DATA(D3D_Streams),XDK_KEY(Stream_Size),XDK_KEY(Stream_Stride),XDK_KEY(Stream_Buffer));
    const auto capture=[&] {
        struct IO {
            mem::BackingLease lease;
            void Require(uint32_t at,uint32_t bytes){
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
                temp_recomp::IndexedSourceCallScope::RequireReadable(at,bytes);
#endif
                if(!lease.Contains(at,bytes))throw std::invalid_argument("Unmapped older native stream binding");
            }
            uint32_t Read(uint32_t at){Require(at,4);return R32(at);}
        }io;
        io.Require(kDevicePtr,4);
        if(R32(kDevicePtr)!=kDevice)throw std::invalid_argument("Older stream device identity changed");
        const auto binding=xdk::ReadStreamBinding3925(io,kStreams,index,XDK_Stream_Size,XDK_Stream_Stride,XDK_Stream_Buffer);
        Set(g_state.streams[index],{binding.buffer,binding.stride});g_inline_vertex_inputs.ApiStreams();
    };
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    temp_recomp::IndexedSourceCallScope::RetryReadable(capture);
#else
    capture();
#endif
}
#if TEMP_SOURCE_DEVICE_5849
// The library's own record for input tables given without a shader handle. Its handle never changes, its table does.
std::shared_ptr<gpu::VertexShader> CaptureVertexInputRecord(){
    XDK_REQUIRE("native input-table record",XDK_DATA(D3D_VertexInputShader));
    constexpr uint32_t record=SYM(D3D_VertexInputShader);
    xdk::VertexInputTable5849 table;
    {
        mem::BackingLease lease;
        if(!lease.Contains(record,0x114))throw std::invalid_argument("Unmapped native input-table record");
        if(R32(record+4)&1)throw std::invalid_argument("Native input-table state/read-write mode is unsupported");
        std::memcpy(table.data(),HostPtr(record+0x14),sizeof(table));
    }
    return xdk::CaptureVertexInputTable5849(table,record|1u);
}
#endif
void CaptureDeviceCpu3925(bool select_shader=false){
    if(R32(kDevicePtr)!=kDevice)throw std::invalid_argument("Older device identity changed");
    // A nested viewport in SetRenderTarget sees the source's newly published
    // target,after its reference changes and before its completed packet prefix.
    if(target_call3925)CaptureTargets3925();
    std::array<uint32_t,6>viewport_record;
    std::memcpy(viewport_record.data(),HostPtr(kDevice+XDK_CDevice_Viewport),sizeof(viewport_record));
    const auto viewport=xdk::TargetViewport3925(viewport_record,std::bit_cast<float>(Dev(kDevSuperX)),std::bit_cast<float>(Dev(kDevSuperY)));
    if(std::memcmp(&viewport,&g_state.viewport,sizeof(viewport)))Set(g_state.viewport,viewport);
    // The older CPU matrix bank is in native TransformState order. Keep
    // per-matrix updates on a mismatch so recorder dirty blocks stay precise.
    if(std::memcmp(&g_state.transforms,HostPtr(kDevice+kDevTransforms),sizeof(g_state.transforms))){
        for(unsigned type=0;type<10;++type)
            Refresh(xdk::NativeTransform(g_state.transforms,type),kDevice+kDevTransforms+type*64,64);
    }
#if TEMP_LATER_SOURCE_DEVICE
    g_own_constants=(Dev(XDK_CDevice_Flags)&0x200)!=0;  // SetShaderConstantMode with D3DSCM_NORESERVEDCONSTANTS
#endif
    const auto handle=Dev(XDK_CDevice_VertexShaderHandle);
    if(handle&&(select_shader||g_state.vs_handle!=handle)){
        std::shared_ptr<gpu::VertexShader>declaration;
        if(handle&1){
#if TEMP_SOURCE_DEVICE_5849
            if(handle==(SYM(D3D_VertexInputShader)|1u))declaration=CaptureVertexInputRecord();
            else{
#endif
            auto it=g_vs.find(handle);
            if(it==g_vs.end())throw std::invalid_argument("Unknown older native shader handle");
            if(it->second->program_type&&it->second->program_type!=0x2078)
                throw std::invalid_argument("Older state/read-write vertex mode is unsupported");
            declaration=it->second;
#if TEMP_SOURCE_DEVICE_5849
            }
#endif
        }else{
            if(((handle>>8)&15)>4)throw std::invalid_argument("Older FVF texture count exceeds four");
            // 3925 ignores the later point-size FVF bit.
            declaration=g_fvf_layouts.Capture(XDK_VertexShader_RecordVersion==3925?handle&~0x20u:handle);
        }
#if TEMP_SOURCE_DEVICE_5849
        // This library sends the execution mode only when it changes, so the one last sent stays with the new
        // declaration. The next draw publishes both after the commands before it are consumed.
        g_shader_bindings.Declare(declaration);g_inline_vertex_selection.Redeclared();
#else
        g_shader_bindings.Fixed(declaration);g_inline_vertex_selection.Reset();
#endif
        Set(g_state.vs,std::move(declaration));Set(g_state.vs_handle,handle);
    }
}
struct DeviceCpuFp3925 {
    const uint32_t value=_mm_getcsr();
    ~DeviceCpuFp3925(){_mm_setcsr(value);}
};
template<class Original,class After>
uint32_t InvokeDeviceCpu3925(X86Context&ctx,Original original,unsigned arguments,After after,
                             void (*before_prefix)()=nullptr){
    const char*stage="pending native prefix";
    try{
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    if(before_prefix)before_prefix();
    {DeviceCpuFp3925 preserve;CaptureDeviceCpu3925();Walk(Dev(kDevPush));}
    stage="original CPU body";
    const auto stack=ctx.esp;original(ctx,kernel::g_base);
    if(ctx.esp!=stack+(arguments+1)*4)throw std::logic_error("Older device API stack contract changed");
    const auto result=ctx.eax;ctx.esp=stack;DeviceCpuFp3925 preserve;
    // The source CPU body owns references,aliases,FP math and return values.
    // Publish its native views before consuming its completed command prefix.
    stage="native publication";after();if(before_prefix)before_prefix();Walk(Dev(kDevPush));return result;
    }catch(const std::exception&error){LOGR("d3d: older device API %s failed: %s",stage,error.what());throw;}
}
#if TEMP_SOURCE_DEVICE_5849 && !defined(XDK_CDevice_Material)
// Nothing in the reviewed library changes lights or the material, so the defaults stay. SetLight, LightEnable and
// SetMaterial are unreviewed here and stop the build of an image that has them.
#if HAS_D3DDevice_SetLight || HAS_D3DDevice_LightEnable || HAS_D3DDevice_SetMaterial
#error "Lighting of a D3D8LTCG image is not reviewed"
#endif
void CaptureLightingCpu3925(){}
#else
#if defined(XDK_CDevice_Material)
// A table whose layout names the lighting records (4928): the light table, the enabled list and the material.
struct LightingLayoutImage {
    static constexpr uint32_t device_bytes=XDK_CDevice_Size,material=XDK_CDevice_Material;
    static constexpr uint32_t table=XDK_CDevice_Lights,capacity=XDK_CDevice_LightCapacity,enabled=XDK_CDevice_EnabledLights;
    static constexpr uint32_t stride=XDK_Light_Size,flags=XDK_Light_Flags,next=XDK_Light_Next;
};
#endif
void CaptureLightingCpu3925(){
    XDK_REQUIRE("older native lighting",XDK_DATA(D3DDevice_SetLight),XDK_DATA(D3DDevice_LightEnable),XDK_DATA(D3DDevice_SetMaterial));
    if(R32(kDevicePtr)!=kDevice)throw std::invalid_argument("Older lighting device identity changed");
    struct Memory {
        mem::BackingLease lease;
        void Require(uint32_t at,uint64_t bytes){
#if TEMP_RECOMP_OBSERVED_FENCE_3925
            temp_recomp::IndexedSourceCallScope::RequireReadable(at,bytes);
#endif
            if(!lease.Contains(at,bytes))throw std::invalid_argument("Unmapped older CPU lighting storage");
        }
        // The snapshot reader validates each entire record before reading its fields.
        uint32_t Read(uint32_t at){return R32(at);}
        void Copy(uint32_t at,void*out,uint32_t bytes){std::memcpy(out,HostPtr(at),bytes);}
    }memory;
#if defined(XDK_CDevice_Material)
    const auto state=xdk::CaptureLighting3925<LightingLayoutImage>(kDevice,memory);
#elif XDK_VertexShader_RecordVersion == 4134
    const auto state=xdk::CaptureLighting3925<xdk::LightingLayout4134>(kDevice,memory);
#else
    const auto state=xdk::CaptureLighting3925(kDevice,memory);
#endif
    // Stage the complete read before publishing any field. No source pointers
    // escape this scope; queued draws retain their own typed state snapshots.
    if(std::memcmp(&g_state.material,&state.material,sizeof(state.material)))Set(g_state.material,state.material);
    static constexpr std::array<gpu::Light,8> empty_lights{};
    const auto& lights = state.lights ? *state.lights : empty_lights;
    if(std::memcmp(g_state.lights.data(),lights.data(),sizeof(lights)))Set(g_state.lights,lights);
    if(g_state.light_enable!=state.enabled)Set(g_state.light_enable,state.enabled);
}
#endif
#if TEMP_SOURCE_DEVICE_5849
// The table is the native one.
void CaptureDeferredCpu3925(){
    CaptureDeviceCpu3925();
    constexpr uint32_t first=gpu::kRsDeferredFirst,count=166-first;
    ReadNativeReturnData(kRenderState+first*4,count*4);
    Refresh(&g_state.rs[first],kRenderState+first*4,count*4);
}
#elif XDK_VertexShader_RecordVersion == 4134
// 82 simple, 35 deferred and 29 complex states, the same states in the same
// order as the native table except for SAMPLEALPHA, which came later.
void CaptureDeferredCpu3925(){
    CaptureDeviceCpu3925();
    ReadNativeReturnData(kRenderState+82*4,64*4);
    Refresh(&g_state.rs[92],kRenderState+82*4,32*4);
    Refresh(&g_state.rs[136],kRenderState+117*4,22*4);
    Refresh(&g_state.rs[159],kRenderState+139*4,7*4);
}
#else
void CaptureDeferredCpu3925(){
    CaptureDeviceCpu3925();
    ReadNativeReturnData(kRenderState+82*4,34*4);
    // Common fog/lighting/point fields. The two remaining old deferred slots
    // have no native consumer; their source CPU words remain untouched.
    Refresh(&g_state.rs[92],kRenderState+82*4,32*4);
    // Reviewed original complex dispatch ordering,including the later inserted
    // multisample-render-target-mode slot that has no older counterpart.
    Refresh(&g_state.rs[136],kRenderState+116*4,19*4);
    Refresh(&g_state.rs[156],kRenderState+135*4,9*4);
}
#endif
void ResetSourceDrawState() {
    g_state_data=gpu::State{}; g_native_draw_state.InvalidatePublication();g_immediate_shader_views.Clear();g_viewport_origin3925.Reset();
    g_shader_bindings.Reset();g_inline_vertex_program.Reset();g_inline_vertex_program_cache.Reset();
    g_inline_vertex_selection.Reset();g_inline_vertex_inputs.Reset();g_indexed_carryover.Invalidate();
    g_inline_pixel_program.Reset();g_inline_raster.Reset();g_inline_fog.ResetDevice();g_inline_clear.Reset();
    g_inline_window_clip.Reset();g_inline_surface_clip.Reset();g_inline_textures.Reset();g_inline_lighting.Reset();
    g_inline_constants.Reset();g_compat_simple.fill(0);g_fvf_system_programs.Reset();
    g_buffer_copy_format=g_buffer_copy_pitch=0;g_buffer_copy_operation=3;
}
#if XDK_VertexShader_RecordVersion == 3925
struct DeviceCreateHost3925 {
    X86Context& ctx;

    static mem::BackingLease AcquireBacking() { return {}; }
    static void* Pointer(uint32_t address) { return HostPtr(address); }
    static uint32_t ReadWord(uint32_t address) { return R32(address); }
    static void WriteWord(uint32_t address, uint32_t value) { W32(address, value); }
    static auto& GraphicsMutex() { return g_lock; }
    static bool EnsureRenderer(uint32_t width, uint32_t height) { return EnsureNativeBackend(width, height); }
    static void ReleasePresentation() { ReleaseSourcePresentation3925(); }
    static void ReleaseSourceFences() { ReleaseNativeSourceFences(); }
    static void InvalidateProjection() { g_native_projection_ready = false; }
    static void SelectGpuWork() { gpu::SelectSourcePresentationGpuWork(*g_backend); }

    void InitializePushAndSourceFences() {
        ScratchPush();
        InitializeNativeSourceFences(ctx);
    }
    uint32_t ReservePush() {
        if (uint64_t(Dev(kDevPush)) + 16 >= Dev(kDevThreshold)) return ScratchPush(16);
        return Dev(kDevPush);
    }
    void SetTile(uint32_t slot, const std::array<uint32_t, 6>& record) {
        const auto stack = ctx.esp;
        ctx.esp -= sizeof(record);
        try {
            {
                mem::BackingLease lease;
                if (!lease.Contains(ctx.esp, sizeof(record)))
                    throw std::invalid_argument("Unmapped older tile call stack");
                std::memcpy(HostPtr(ctx.esp), record.data(), sizeof(record));
            }
            GUEST_CALL(D3DDevice_SetTile, ctx, {slot, ctx.esp});
        } catch (...) {
            ctx.esp = stack;
            throw;
        }
        ctx.esp = stack;
    }

    static void ResetDrawState() { ResetSourceDrawState(); }
    void ConfigureDisplay(uint32_t miniport, const std::array<uint32_t, 13>& present, uint32_t pitch) {
        GUEST_CALL(TEMP_D3DDisplayConfig, ctx,
                   {miniport, present[0], present[1], present[11], present[10], present[2], present[12], pitch});
    }
    void InitializeDefaultTargets(uint32_t color, uint32_t depth) {
        SetDev(XDK_CDevice_VertexShader, SYM(D3D_FvfShader));
        GUEST_CALL(D3DDevice_SetVertexShader, ctx, {2});
        GUEST_CALL(D3DDevice_SetRenderTarget, ctx, {color, depth});
        ApplyDefaultStates(ctx);
        CaptureDeviceCpu3925();
        GUEST_CALL(D3DDevice_Clear, ctx, {0, 0, 3, 0, 0x3f800000, 0});
    }
    static void InitializePresentation() { InitializeSourcePresentation3925(); }
    static void StartRefresh() { InitializeVerticalBlank(); }
    static void ReportCreated(uint32_t width, uint32_t height, uint32_t format, uint32_t count, bool depth) {
        LOGI("d3d: older CreateDevice %ux%u format %X buffers %u depth %u",
             width, height, format, count, unsigned(depth));
    }
};

uint32_t CreateDevice3925(X86Context&ctx,uint32_t behavior,uint32_t parameters,uint32_t output){
    XDK_REQUIRE("older native device",XDK_DATA(D3D_pDeviceShadow),XDK_DATA(D3D_FvfShader),
        XDK_DATA(D3D_TextureFormatTable),XDK_DATA(D3D_TilePitchTable),XDK_DATA(TEMP_D3DDisplayConfig),
        XDK_DATA(D3DDevice_SetVertexShader),XDK_DATA(D3DDevice_SetRenderTarget),
        XDK_DATA(D3DDevice_SetViewport),XDK_DATA(D3DDevice_SetTile),XDK_DATA(D3D_InitDefaultState));
    const temp_recomp::DeviceCreateBindings3925 bindings{
        .device = kDevice,
        .publication = kDevicePtr,
        .shadow_publication = SYM(D3D_pDeviceShadow),
        .render_states = kRenderState,
        .format_table = SYM(D3D_TextureFormatTable),
        .pitch_table = SYM(D3D_TilePitchTable),
        .device_bytes = XDK_CDevice_Size,
        .push = XDK_CDevice_Push,
        .threshold = XDK_CDevice_PushThreshold,
        .render_target = XDK_CDevice_RenderTarget,
        .depth = XDK_CDevice_Depth,
        .z_scale = XDK_CDevice_ZScale,
        .shader = XDK_CDevice_VertexShader,
        .shader_handle = XDK_CDevice_VertexShaderHandle,
        .blank_version = XDK_VBlank_RecordVersion,
        .blank_callback = XDK_CDevice_VBlankCallback,
        .blank_event = XDK_CDevice_VBlankEvent,
        .blank_count = XDK_CDevice_VBlankCount,
    };
    DeviceCreateHost3925 host{ctx};
    return temp_recomp::CreateDevice3925(host, bindings,
        {g_frame_w, g_frame_h, g_scanout_format, g_buffer_count, g_buffers, g_depth, g_framebuffer_mode},
        behavior, parameters, output);
}
#endif
} } // namespace d3d
#endif
