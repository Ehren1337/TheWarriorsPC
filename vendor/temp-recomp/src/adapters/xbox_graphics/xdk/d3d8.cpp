#include "gpu/vertex_input_census.h"
#include "gpu/geometry_source_census.h"
#include "deferred_vertex_unorm.h"
// Direct3D 8 (XDK 5849) entry points the title calls, implemented on the host renderer.
// Resource creation, locking and the XG helpers stay recompiled: they only manage memory.
#include <algorithm>
#include <atomic>
#include <bit>
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
#include "core/guest_execution_scope.h"
#endif
#include "../../../../src/adapters/xbox_graphics/depth_scale.h"
#include "cpu/x86_ops.h"
#include "../../../../src/adapters/xbox_graphics/depth_surface_metadata.h"
#include "../../../../src/adapters/xbox_graphics/direct_render_targets.h"
#include "xdk/constant_mode.h"
#include "xdk/gamma_state.h"
#include "xdk/native_device_status.h"
#include "xdk/pixel_shader_record.h"
#include "xdk/binding_state.h"
#include "xdk/texture_state_shadow.h"
#include "../../../../src/adapters/xbox_graphics/texture_state_3925.h"
#include "../../../../src/adapters/xbox_graphics/tile_memory.h"
#include "../../../../src/adapters/xbox_graphics/vertex_input_table.h"
#include "../../../../src/adapters/xbox_graphics/direct_vertex_inputs.h"
#include "../../../../src/adapters/xbox_graphics/inline_vertex_program.h"
#include "../../../../src/adapters/xbox_graphics/inline_vertex_selection.h"
#include "../../../../src/adapters/xbox_graphics/recorded_push_buffer.h"
#include "../../../../src/adapters/xbox_graphics/inline_indexed_inputs.h"
#include "../../../../src/adapters/xbox_graphics/indexed_draw_geometry.h"
#include "../../../../src/adapters/xbox_graphics/indexed_draw_input_cache.h"
#include "../../../../src/runtime/guest_physical_address.h"
#include "xdk/indexed_primitive_run.h"
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
#include "indexed_packer_tails.generated.h"
#include "indexed_committed_draws.h"
#include "indexed_prepared_draws.h"
#include "indexed_shared_upload.h"
#include "indexed_source_call_scope.h"
#include "indexed_stream_prefix.h"
#include "indexed_submission_prefix.h"
#endif
#include "xdk/owned_return_routing.h"
#include "../../../../src/adapters/xbox_graphics/scoped_return_journal.h"
#include "xdk/inline_pixel_program.h"
#include "xdk/inline_clear.h"
#include "xdk/inline_window_clip.h"
#include "xdk/inline_surface_clip.h"
#include "../../../../src/adapters/xbox_graphics/inline_texture.h"
#include "../../../../src/adapters/xbox_graphics/source_state_lag.h"
#include "../../../../src/adapters/xbox_graphics/inline_user_vertices.h"
#include "../../../../src/adapters/xbox_graphics/native_push_recording.h"
#include "../../../../src/adapters/xbox_vertex_assembly.h"
#include "../../../../src/adapters/xbox_graphics/inline_state_dispatch.h"
#include "xdk/inline_constant_cursor.h"
#include "gpu/geometry_record.h"
#include "queued_producer_geometry.h"
#include "xdk/pixel_shader_release.h"
#include "xdk/pixel_constant_update.h"
#include "gpu/pixel_constant_values.h"
#include "xdk/immediate_shader_views.h"
#include "xdk/viewport_request.h"
#include "xdk/scissors.h"
#include "kernel/memory_lease.h"
#include "kernel/fresh_event.h"
#include "kernel/presented_frame_wait.h"
#include <chrono>
#include <cmath>
#include <map>
#include <thread>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#include "app/app.h"
#include "core/diag.h"
#include "../../../../src/runtime/managed_worker_lifetime.h"
#include "../../../../src/runtime/native_host_worker.h"
#include "core/display_pacing.h"
#include "../../../../src/adapters/xbox_graphics/vertical_blank.h"
#include "../../../../src/runtime/display_phase.h"
#include "gpu/backend.h"
#include "native_graphics_device.h"
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "consumer_input_capture.h"
#endif
#include "gpu/callback.h"
#include "xdk/gpu_callback_service.h"
#include "xdk/native_semaphore_callback.h"
#include "gpu/completion_retirement.h"
#include "gpu/completion_wait_hint.h"
#include "constant_vectors.h"
#include "native_handle_snapshot_cache.h"
#include "inline_constant_update.h"
#include "source_queue_prefix.h"
#include "inline_constant_control.h"
#include "inline_constant_large.h"
#include "inline_constant_writer.h"
#include "vertex_attributes.h"
#include "vertex_attribute_update.h"
#include "vertex_attribute_policy.h"
#include "presentation_setup.h"
#include "source_address_span.h"
#include "xdk/native_presentation_setup.h"
#include "resource_data_access.h"
#include "resource_access_policy.h"
#include "xdk/native_surface_lock.h"
#include "surface_lock_policy.h"
#include "native_stack_uniform_producer.h"
#include "xdk/native_stack_uniform_direct.h"
#include "xdk/native_stack_uniform_source.h"
#include "native_uniform_producer.h"
#include "xdk/native_preparation_scope.h"
#include "xdk/native_primitive_scope.h"
#include "xdk/native_gather_primitive_scope.h"
#if __has_include("image_native_gather.h")
#include "image_native_gather.h"
#else
#define IMAGE_NATIVE_GATHER_PRIMITIVE_COUNT 0
#endif
#if __has_include("image_native_primitive.h")
#include "image_native_primitive.h"
#else
#define IMAGE_NATIVE_PRIMITIVE_COUNT 0
#endif
#if __has_include("image_native_preparation.h")
#include "image_native_preparation.h"
#else
#define IMAGE_NATIVE_PREPARATION_COUNT 0
#endif
#include <utility>
#include "stack_uniform_policy.h"
#include "native_preparation_control.h"
#include "native_stack_source_control.h"
#include "core/log_once.h"
#if __has_include("image_native_stack_source.h")
#include "image_native_stack_source.h"
#else
#define IMAGE_NATIVE_STACK_SOURCE_WRITER 0
#endif
#if __has_include("image_native_stack_uniform.h")
#include "image_native_stack_uniform.h"
#else
#define IMAGE_NATIVE_STACK_UNIFORM_WRITER 0
#endif
#if __has_include("image_native_surface_lock.h")
#include "image_native_surface_lock.h"
#else
#define IMAGE_NATIVE_SURFACE_LOCK 0
#define IMAGE_NATIVE_SURFACE_FORMAT_TABLE 0
#endif

#include "xdk/native_attribute_batch.h"
#include "gpu/ext.h"
#include "source_graphics_traffic.h"
#include "uniform_caller_observer.h"
#include "uniform_call_capture_scope.h"
#include "queue_capture_scope.h"
#include "producer_batch_traffic.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "xdk/d3d8.h"
#include "xdk/hle.h"
// The library's own code keeps the device record and writes its command stream;
// the runtime reads the record and walks the commands. 3925, 4134 and the link
// time generated 5849 library differ in offsets, tables and presentation, not
// in this division. The ordinary 5849 library is replaced instead.
#define TEMP_SOURCE_DEVICE_5849 (XDK_Device_SourceRecord == 5849)
#define TEMP_LATER_SOURCE_DEVICE (XDK_VertexShader_RecordVersion == 4134 || TEMP_SOURCE_DEVICE_5849)
#define TEMP_SOURCE_DEVICE (XDK_VertexShader_RecordVersion == 3925 || TEMP_LATER_SOURCE_DEVICE)
// The stack slots the original of a replaced function pops, for the wrappers that run it.
template<size_t N>
consteval unsigned SourceStackArgs(const char (&name)[N], unsigned count) {
    const auto map = ::hle::Find(name);
    return map.mapped ? map.pops : count;
}
#define SOURCE_STACK_ARGS(name, count) SourceStackArgs(#name, count)

#if XDK_VertexShader_RecordVersion == 5849 && !TEMP_SOURCE_DEVICE_5849 && HAS_D3DDevice_Release && HAS_D3DDevice_AddRef && \
    HAS_D3D_InternalRelease && HAS_D3DResource_Release && \
    HAS_D3D_ResourceDestroy && HAS_D3D_ResourceUnregister && defined(XDK_CDevice_ReferenceCount)
#define TEMP_NATIVE_DEVICE_RELEASE_5849 1
#include "../../../../src/runtime/device_release_5849.h"
#include "../../../../src/adapters/xbox_graphics/device_create_5849.h"
#include "retained_depth.h"
#include "gpu/target_snapshot.h"
#else
#define TEMP_NATIVE_DEVICE_RELEASE_5849 0
#endif
#include "xdk/layout.h"
#include "xdk/simple_state.h"
#include "xdk/sampler_state.h"
#include "xdk/pipeline_state.h"
#include "xdk/fragment_state.h"
#include "xdk/transforms.h"
#include "xdk/lighting.h"
#include "xdk/pixel_key_source.h"
#include "xdk/native_draw_state.h"
#include "refresh_texture_stage_words.h"
#include "xdk/viewport_origin_3925.h"
#include "xdk/palette_source.h"
#include "xdk/image_source.h"
#include "xdk/stream_source.h"
#include "xdk/surface_memory_source.h"
#include "xdk/surface_source.h"
#include "xdk/surface_upload_source.h"
#include "../../../../src/adapters/xbox_graphics/source_fence_runtime.h"
#include "../../../../src/adapters/xbox_graphics/source_fence_packet.h"
#include "xdk/source_command_diagnostics.h"
#include "xdk/command_stream_cursor.h"
#include "../../../../src/adapters/xbox_graphics/source_command_stream.h"
#include "xbox_method_packet.h"
#include "xdk/buffer_return_patch.h"
#include "xdk/inline_constant_buffer.h"
#include "xdk/visibility_reports.h"
#include "xdk/vertex_program_source.h"
#include "xdk/shader_record.h"
#include "xdk/native_shader_binding.h"
#include "xdk/fvf_system_program.h"
#include "xdk/screen_space_offset.h"
#include "../../../../src/adapters/xbox_graphics/vertex_layout_source.h"
#include "xdk/fvf_layout_source.h"
#include "../../../../src/adapters/xbox_graphics/inline_vertex_batch.h"
#include "../../../../src/adapters/xbox_graphics/inline_color_surface.h"
#include "../../../../src/adapters/xbox_graphics/inline_surface_pair.h"
#include "xdk/inline_callback.h"
#include "../../../../src/adapters/xbox_graphics/framebuffer_delivery.h"
#include "xdk/source_presentation_3925.h"
#include "kernel/native_display_field.h"
#include "vertex_pack.h"
#include "packed_float4_layout.h"
#include "primitive_register_capture.h"
#include "dynamic_immediate_rows.h"
#include "xdk/pixel_combiner_source.h"
#include "../../../../src/adapters/xbox_graphics/fixed_pixel_source.h"
#include "../../../../src/adapters/xbox_graphics/deferred_draw_state.h"
#include "xdk/surface_copy_source.h"

namespace dispatch {X86Func*Find(uint32_t guest);}

using namespace kernel;
static void RefreshNativeProjectionFixedProgram(uint16_t precision);

// configs written before the SDK knew the name
#ifndef SYM_D3DDevice_BeginPush
#define SYM_D3DDevice_BeginPush FFFFFE00
#define HAS_D3DDevice_BeginPush 0
#endif
#ifndef SYM_D3DDevice_EndPush
#define SYM_D3DDevice_EndPush FFFFFE01
#define HAS_D3DDevice_EndPush 0
#endif
#ifndef HAS_TEMP_InlineVertexConstantWriter
#define HAS_TEMP_InlineVertexConstantWriter 0
#endif
#ifndef HAS_TEMP_ConstantLargeReserve
#define HAS_TEMP_ConstantLargeReserve 0
#endif
#ifndef HAS_TEMP_InlineVertexAttribute2f
#define HAS_TEMP_InlineVertexAttribute2f 0
#endif
#ifndef HAS_TEMP_InlineVertexAttribute4f
#define HAS_TEMP_InlineVertexAttribute4f 0
#endif
#ifndef HAS_TEMP_InlineVertexAttribute4ub
#define HAS_TEMP_InlineVertexAttribute4ub 0
#endif
#ifndef HAS_TEMP_InlineVertexAttributeColor
#define HAS_TEMP_InlineVertexAttributeColor 0
#endif
#ifndef HAS_TEMP_ResourceDataAcquire
#define HAS_TEMP_ResourceDataAcquire 0
#endif
#ifndef HAS_TEMP_ResourceDataAcquireWait
#define HAS_TEMP_ResourceDataAcquireWait 0
#endif
#ifndef HAS_D3D_FvfShader
#define HAS_D3D_FvfShader 0
#define SYM_D3D_FvfShader FFFFFD00
#endif
#ifndef HAS_D3D_VertexShaderConstants
#define HAS_D3D_VertexShaderConstants 0
#define SYM_D3D_VertexShaderConstants FFFFFD01
#endif
#ifndef SYM_D3DDevice_SetPalette
#define SYM_D3DDevice_SetPalette FFFFFE02
#define HAS_D3DDevice_SetPalette 0
#endif
#ifndef SYM_D3DDevice_GetVertexShaderFunction
#define SYM_D3DDevice_GetVertexShaderFunction FFFFFE03
#define HAS_D3DDevice_GetVertexShaderFunction 0
#endif

#ifndef HAS_D3D_FvfSystemProgram
#define HAS_D3D_FvfSystemProgram 0
#define SYM_D3D_FvfSystemProgram FFFFFC00
#endif
#ifndef HAS_D3D_FvfProgramNoFog
#define HAS_D3D_FvfProgramNoFog 0
#define SYM_D3D_FvfProgramNoFog FFFFFC01
#endif
#ifndef HAS_D3D_FvfProgramFogCompact
#define HAS_D3D_FvfProgramFogCompact 0
#define SYM_D3D_FvfProgramFogCompact FFFFFC02
#endif
#ifndef HAS_D3D_FvfProgramFog
#define HAS_D3D_FvfProgramFog 0
#define SYM_D3D_FvfProgramFog FFFFFC03
#endif
#ifndef HAS_D3D_FvfUnit
#define HAS_D3D_FvfUnit 0
#define SYM_D3D_FvfUnit FFFFFC04
#endif
#ifndef HAS_D3D_FvfBiasDefault
#define HAS_D3D_FvfBiasDefault 0
#define SYM_D3D_FvfBiasDefault FFFFFC05
#endif
#ifndef HAS_D3D_FvfBiasAlternate
#define HAS_D3D_FvfBiasAlternate 0
#define SYM_D3D_FvfBiasAlternate FFFFFC06
#endif

#ifndef HAS_D3D_ScreenSpaceOffsetBias
#define HAS_D3D_ScreenSpaceOffsetBias 0
#define SYM_D3D_ScreenSpaceOffsetBias FFFFFC07
#endif

namespace d3d {

auto PresentFramebufferOffset(uint32_t physical)->void;

namespace {

// A/B switch: 0 draws on the title's thread, as before
#ifndef XBE_RENDER_THREAD
#define XBE_RENDER_THREAD 1
#endif
constexpr bool kRenderThread = XBE_RENDER_THREAD;

// perf diagnostic: title time inside one XDK draw call, into gpu::g_perf_hle_ns; the clock is read only with XBE_PERF
struct HleScope {
    bool on = diag::Perf();
    std::chrono::steady_clock::time_point t =
        on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    ~HleScope() {
        if (on)
            gpu::g_perf_hle_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                               std::chrono::steady_clock::now() - t).count());
    }
};

// D3D globals of this build
constexpr uint32_t kDevice = SYM(D3D_Device);        // the static CDevice, g_pDevice points at it
constexpr uint32_t kDevicePtr = SYM(D3D_pDevice);
constexpr uint32_t kIndexData = SYM(D3D_IndexData);  // index data base the inline draws read
constexpr uint32_t kDirtyFlags = SYM(D3D_DirtyFlags);
constexpr uint32_t kTextureState = SYM(D3D_DeferredTextureState);  // [4][32]
constexpr uint32_t kRenderState = SYM(D3D_RenderState);            // [166]
constexpr uint32_t kStreams = SYM(D3D_Streams);                    // [16] stride, offset, buffer
constexpr uint32_t kSimpleEncode = SYM(D3D_SimpleRenderStateEncode);

// CDevice fields mirrored so the recompiled getters and resource code see what the XDK would
constexpr uint32_t kDevPush = XDK_CDevice_Push, kDevThreshold = XDK_CDevice_PushThreshold,
                   kDevBaseVertex = XDK_CDevice_BaseVertex, kDevIndexBuffer = XDK_CDevice_IndexBuffer,
                   kDevTextures = XDK_CDevice_Textures, kDevRenderTarget = XDK_CDevice_RenderTarget,
                   kDevDepth = XDK_CDevice_Depth, kDevSwapCount = XDK_CDevice_SwapCount,
                   kDevBackBuffer = XDK_CDevice_BackBuffer, kDevFrontBuffer = XDK_CDevice_FrontBuffer,
                   kDevZScale = XDK_CDevice_ZScale, kDevSuperX = XDK_CDevice_SuperSampleX,
                   kDevSuperY = XDK_CDevice_SuperSampleY, kDevTransforms = XDK_CDevice_Transforms,
                   kDevPalettes = XDK_CDevice_Palettes;
constexpr uint32_t kStageStates = XDK_TextureState_Stage, kStreamSize = XDK_Stream_Size;

// XBE_SYNC_REPORT=1 only: table state that reached a walker-submitted draw
// before its command. Null otherwise; nothing below runs.
const std::unique_ptr<xdk::SourceStateLag> g_source_lag = XDK_VertexShader_RecordVersion != 4134 && xdk::SourceStateLag::Requested()
    ? std::make_unique<xdk::SourceStateLag>(XDK_VertexShader_RecordVersion == 3925, kStageStates,
                                            xdk::SourceStateLag::Requested() == 2) : nullptr;
#if TEMP_SOURCE_DEVICE_5849
bool g_source_device_retired = false;  // the device teardown is releasing resources; graphics lock held
#endif
bool g_source_walking = false;  // primitives submitted now come from the command walker
uint32_t SourceLagWord(const xdk::SourceStateLag::Watch& watch) {
    return R32((watch.texture ? kTextureState : kRenderState) + watch.offset);
}

// The title's state. g_state is const here: every write goes through Set, Load or Refresh, which mark the 64 byte
// blocks they write (gpu::State::Mark). The render thread's recorder compares only marked blocks with what it sent,
// so a write that did not mark would never reach the renderer.
gpu::State g_state_data;
const gpu::State& g_state = g_state_data;
std::atomic<bool> g_fixed_pixel_dirty{true};
xdk::NativeDrawStatePublisher g_native_draw_state;
xdk::ViewportOrigin3925 g_viewport_origin3925;

// field = v, marked
template <typename T>
void Set(const T& field, const std::type_identity_t<T>& v) {
    const_cast<T&>(field) = v;
    g_state.Mark(&field, sizeof(T));
}

// the field's bytes from the title's memory at va, marked
template <typename T>
void Load(const T& field, uint32_t va) {
    static_assert(std::is_trivially_copyable_v<T>);
    std::memcpy(const_cast<T*>(&field), HostPtr(va), sizeof(T));
    g_state.Mark(&field, sizeof(T));
}

// n bytes of the title's memory at va over g_state's bytes at p, marked when they differ
bool Refresh(const void* p, uint32_t va, size_t n) {
    if (!std::memcmp(p, HostPtr(va), n)) return false;
    std::memcpy(const_cast<void*>(p), HostPtr(va), n);
    g_state.Mark(p, n);
    return true;
}

temp_recomp::NativeGraphicsDevice g_graphics_device;
const auto& g_backend = g_graphics_device.Backend();

// The push buffer a title is recording (D3DDevice_BeginPushBuffer until EndPushBuffer, native_push_recording.h).
// The observer outlives every recording: a setter on another guest thread may still be in Mark when one ends.
std::shared_ptr<xdk::NativePushRecording> g_push_recording;
struct PushWriteObserver final : gpu::StateWriteObserver {
    std::mutex mutex;
    std::shared_ptr<xdk::NativePushRecording> target;
    void Written(size_t offset, size_t bytes) override {
        std::lock_guard<std::mutex> lock(mutex);
        if (target) target->Written(offset, bytes);
    }
} g_push_write_observer;
void RequireNoNativePushRecording(const char* operation) {
    if (!g_push_recording) return;
    LOGE("d3d: %s inside a recorded push buffer is unsupported", operation);
    throw std::logic_error("Operation inside a natively recorded push buffer");
}
void PublishNativeCompletedDeviceResults();
// Full completion includes CPU visibility of earlier original results.
// Publish only ended queries;newer active counters retain their native scope.
void CompleteNativeGpuWork(const char* reason) {
    TEMP_XBE_ZONE("Native source GPU completion");
    TEMP_XBE_ZONE_TEXT(reason,std::strlen(reason));
    g_backend->Flush();
    PublishNativeCompletedDeviceResults();
}
std::exception_ptr g_native_cache_failure;
xdk::SourceFenceTimeline g_source_fences;
uint32_t g_source_report=0,g_source_segments=0;
using temp_recomp::PendingSourceFenceStorage;

void PollNativeSourceFences();
std::chrono::steady_clock::time_point g_front_buffer_shown;
void PollNativeVisibilityReports();
void DrainNativeVisibilityReports();
void WaitNativeSourceTime(X86Context&,uint32_t);
void InitializeNativeSourceFences(X86Context&);
void InitializeNativeSourceFences(X86Context&, PendingSourceFenceStorage&);
void InitializeNativeConstantBuffers();
void ReleaseNativeSourceFences();
temp_recomp::GuestRecursiveMutex g_lock;

std::unordered_map<uint32_t, std::shared_ptr<gpu::VertexShader>> g_vs;
xdk::ImmediateShaderViews g_immediate_shader_views;
xdk::NativeShaderBindings<136> g_shader_bindings;
static xdk::InlineVertexSelection g_inline_vertex_selection;
static xdk::InlineVertexInputs g_inline_vertex_inputs;
// D3DDevice_SetVertexShaderInput's streams (direct_vertex_inputs.h). While they are in force the draws read them
// with base vertex 0, and the stream table's own bindings wait in regular.
struct DirectVertexInputs {
    bool active = false;
    std::shared_ptr<gpu::VertexShader> declaration;  // the rows the inputs were set with
    std::array<gpu::State::Stream, 16> regular{};
    // A selected program drawn with other rows: the program with the rows' layout, and the shader it stands for.
    std::shared_ptr<gpu::VertexShader> combined, selected;
};
static DirectVertexInputs g_direct_inputs;
static xdk::IndexedAttributeCarryover g_indexed_carryover;
std::array<uint32_t,xdk::simple::kWordCount> g_compat_simple{};
static xdk::InlinePixelProgram g_inline_pixel_program;
static xdk::InlineRasterState g_inline_raster;
static xdk::InlineFogState g_inline_fog;
static xdk::InlineSpecularState g_inline_specular;
static xdk::InlineTextureCoordinateState g_inline_texcoords;
static xdk::InlineLightingState g_inline_lighting;
static xdk::InlineClear g_inline_clear;
static xdk::InlineWindowClip g_inline_window_clip;
static xdk::InlineSurfaceClip g_inline_surface_clip;
static xdk::InlineTextureBindings g_inline_textures;
static xdk::InlineConstantCursor g_inline_constants;
xdk::InlineVertexProgramUpload g_inline_vertex_program;
xdk::InlineVertexProgramCache g_inline_vertex_program_cache;
xdk::FvfSystemPrograms g_fvf_system_programs;
xdk::FvfLayoutBindings g_fvf_layouts;
std::unordered_map<uint32_t, std::shared_ptr<gpu::PixelShader>> g_ps;
// Borrowed game records can be recycled without a host Create/Delete pair.
// Cache ownership is bounded; draw State snapshots retain their own shaders.
temp_recomp::NativeHandleSnapshotCache<gpu::PixelShader,256> g_inline_ps;
std::array<uint32_t, 3> g_buffers{};  // front, back surfaces
uint32_t g_buffer_count = 2;
uint32_t g_depth = 0;
std::array<uint32_t, 4> g_switch_texture_headers{};
#if TEMP_NATIVE_DEVICE_RELEASE_5849
temp_recomp::FramebufferOwnership g_native_framebuffers;
void RestoreNativeHeldFramebuffer(uint32_t resource, bool depth);
void RestoreMaterializedColor(uint32_t resource);
void TrackInlineTarget(gpu::Surface surface, bool depth);
void ReclaimReleasedTitleBackings();
thread_local unsigned g_native_device_callback_depth = 0;
struct NativeDeviceCallbackScope {
    NativeDeviceCallbackScope() { ++g_native_device_callback_depth; }
    ~NativeDeviceCallbackScope() { --g_native_device_callback_depth; }
};
#endif
uint32_t g_scanout_format=0;
xdk::FramebufferMode g_framebuffer_mode;
uint32_t g_frame_w = 640, g_frame_h = 480;  // the console's frame, what the title asked CreateDevice for
uint32_t g_scratch_push = 0, g_scratch_size = 0;
uint32_t g_walk = 0;  // first scratch command not read yet
uint32_t g_buffer_copy_format=0,g_buffer_copy_pitch=0,g_buffer_copy_operation=0;

uint32_t Dev(uint32_t off) { return R32(kDevice + off); }
void SetDev(uint32_t off, uint32_t v) {
    if(off==0&&xdk::SourceCommandTraceEnabled())xdk::TraceSourceCommand("native-push",R32(kDevice),v,0,0);
    W32(kDevice + off, v);
}

// The device's own references: a count in bits 19 to 22 of the resource's first dword. A surface's first one
// also holds its parent. The library's functions do it when the image has them, inlined ones are done here.
void AddRef(X86Context& ctx, uint32_t res) {
    if (!res) return;
#if HAS_D3D_InternalAddRef
    GUEST_CALL(D3D_InternalAddRef, ctx, {res});
#else
    (void)ctx;
    uint32_t common = R32(res);
    if (!(common & 0x780000) && (common & 0x70000) == 0x50000)
        if (uint32_t parent = R32(res + 0x14)) W32(parent, R32(parent) + 0x80000);
    W32(res, R32(res) + 0x80000);
#endif
}
void Release(X86Context& ctx, uint32_t res) {
    if (!res) return;
#if HAS_D3D_InternalRelease
    GUEST_CALL(D3D_InternalRelease, ctx, {res});
#else
    (void)ctx;
    // the library frees a resource nothing holds any more; without its function the memory stays
    auto drop = [](uint32_t r) {
        W32(r, R32(r) - 0x80000);
        if (!(R32(r) & 0x78FFFF)) LOG_FIRST(8, "d3d: resource %08X is not freed, the image has no D3D_InternalRelease", r);
    };
    uint32_t common = R32(res);
    if ((common & 0x780000) == 0x80000 && (common & 0x70000) == 0x50000)
        if (uint32_t parent = R32(res + 0x14)) drop(parent);
    drop(res);
#endif
}

static bool g_raw_color_dma_changed=false,g_raw_color_layout_changed=false;
// The surface format word the command stream last carried, whichever reader consumed it. The library's own
// target routine sends it again when the back buffer scale or a multisample state changes; the same word again does
// not change the layout.
static uint32_t g_raw_color_format_word=0;
static bool g_raw_color_format_known=false;
static bool g_inline_callback_active=false;
void Walk(uint32_t end);

// Hardware commands a caller still pushes go to a scratch buffer, rewound at every request once Walk has read it
static constexpr uint32_t kInitialPushScratchBytes = 0x10000;

// Hardware commands a caller still pushes go to a scratch buffer, rewound at every request once Walk has read it.
uint32_t ScratchPush(uint32_t bytes = 0) {
    temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::ScratchReset, bytes);
    Walk(Dev(kDevPush));
    const uint64_t rounded = (uint64_t(bytes) + 0x1fff) & ~uint64_t(0xfff);
    if (rounded > mem::kPhysicalSize) throw std::bad_alloc();
    const uint32_t need = std::max(kInitialPushScratchBytes, uint32_t(rounded));
    if (need > g_scratch_size) {
        const auto replacement = mem::AllocContiguous(need, 0, UINT32_MAX, mem::kPage);
        if (!replacement) throw std::bad_alloc();
        if (g_scratch_push) mem::FreeContiguous(g_scratch_push);
        g_scratch_push = replacement;
        g_scratch_size = need;
    }
    SetDev(kDevPush, g_scratch_push);
    SetDev(kDevThreshold, g_scratch_push + g_scratch_size - mem::kPage);
    g_walk = g_scratch_push;
    return g_scratch_push;
}

gpu::Surface SurfaceOf(uint32_t header) {
    gpu::Surface s;
    s.header = header;
    if (header) {
        s.data = R32(header + 4);
        s.format = R32(header + 12);
        s.size = R32(header + 16);
    }
    return s;
}

namespace {
// The host owns these allocations until the complete framebuffer set exists.
// After publication the usual Xbox resource references own each header.
struct PendingFramebuffer {
    uint32_t header = 0;
    uint32_t pixels = 0;

    PendingFramebuffer() = default;
    PendingFramebuffer(const PendingFramebuffer&) = delete;
    PendingFramebuffer& operator=(const PendingFramebuffer&) = delete;

    ~PendingFramebuffer() {
        if (header) mem::FreeSystem(header);
        if (pixels) mem::FreeContiguous(pixels);
    }

    bool Allocate(uint32_t w, uint32_t h, uint32_t fmt, uint32_t bpp) {
        const uint32_t pitch = (w * bpp + 63) & ~63u;
        pixels = mem::AllocContiguous(pitch * h, 0, UINT32_MAX, mem::kPage);
        if (!pixels) return false;
        header = mem::AllocSystem(24);
        if (!header) return false;
        W32(header, 0x000D0001);  // Surface with a device-owned internal reference.
        W32(header + 4, mem::PhysicalFromVirtual(pixels));
        W32(header + 8, 0);
        W32(header + 12, 0x00010021 | (fmt << 8));  // DMA A, 2D, one level.
        W32(header + 16, (w - 1) | (h - 1) << 12 | (pitch / 64 - 1) << 24);
        W32(header + 20, 0);
        return true;
    }

    uint32_t Publish() {
        pixels = 0;
        return std::exchange(header, 0);
    }
};

struct PendingDeviceBuffers {
    std::array<PendingFramebuffer, 3> color;
    PendingFramebuffer depth;
    uint32_t scratch = 0;
    PendingSourceFenceStorage source_fences;

    ~PendingDeviceBuffers() {
        if (scratch) mem::FreeContiguous(scratch);
    }
};
} // namespace

void PublishInlineVertexPrograms(){
    xdk::PublishSourceVertexPrograms(g_shader_bindings, g_inline_vertex_selection,
        [](const auto& shader) { Set(g_state.vs, shader); });
}

#include "xdk/native_return_links.inc"

#if TEMP_SOURCE_DEVICE
void CaptureDeferredCpu3925();
void CaptureLightingCpu3925();
#endif
struct DeferredDrawHost {
    static void Require(uint32_t address, uint32_t bytes) { ReadNativeReturnData(address, bytes); }
#if TEMP_SOURCE_DEVICE
    static void CaptureOlderState() { CaptureDeferredCpu3925(); }
    static void CaptureOlderLighting() { CaptureLightingCpu3925(); }
    static bool NeedsCompleteOlderState() {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        return true;
#else
        return !g_backend || !g_backend->SupportsRecordedGeometry();
#endif
    }
#endif
    static void PublishVertexPrograms() { PublishInlineVertexPrograms(); }
    static bool Refresh(const void* at, uint32_t source, size_t bytes) {
        return d3d::Refresh(at, source, bytes);
    }
    static const uint32_t* TextureWords(uint32_t address) { return static_cast<const uint32_t*>(HostPtr(address)); }
    static auto FixedVertexLayout(uint32_t handle) { return g_fvf_layouts.Capture(handle); }
    static uint32_t DeviceWord(uint32_t offset) { return Dev(offset); }
};

void SyncDeferred() {
    if (g_source_lag && g_source_walking)
        g_source_lag->Draw({!gpu::UsesProgrammableVertexShader(g_state), !g_state.ps}, SourceLagWord,
                           [](const xdk::SourceStateLag::Finding& found) {
            LOGR("sync report: %s reached a walker-submitted draw before its command: table %08X, %08X at the "
                 "previous walk end; vertex shader %08X", found.watch->name.c_str(), found.now, found.was,
                 g_state.vs_handle);
        });
    DeferredDrawHost host;
    xdk::PublishDeferredDrawState<TEMP_SOURCE_DEVICE, XDK_VertexShader_RecordVersion != 3925>(
        {g_state_data, g_fixed_pixel_dirty, g_compat_simple, g_inline_pixel_program,
         g_inline_surface_clip, g_inline_window_clip, g_viewport_origin3925, g_inline_raster,
         g_inline_fog, g_inline_specular, g_native_draw_state, &g_inline_textures, &g_inline_texcoords,
         &g_inline_lighting},
        {kRenderState, kTextureState, kStageStates}, host);
}

float ZScale(const gpu::Surface& zs) {
    return std::bit_cast<float>(xdk::TargetDepthScaleBits(zs.header, zs.format));
}

// The main frame is drawn wider than the console's so an ultrawide display shows more world. The transform to
// console pixels is a scale and an offset: the scale stays, so the picture keeps its pixels per degree and its
// vertical field of view, and the offset moves to the widened frame's centre. Hor+, no stretch. Only the main
// frame grows, so a pass drawn into an off-screen surface of another size keeps its own centre and its own
// numbers. Zero on 16:9 or with ultrawide off, and then nothing below it runs.
bool CaptureNativeReturnSurface(const gpu::Surface&source,gpu::Surface&captured){
    // Surface views retain ImageView::reader. It must outlive queued draws.
    // This adapter is immutable;it retains no game bytes or allocation owners.
    static const xdk::NativeSurfaceSource surface_source;
    return surface_source.CaptureRequired(source,captured);
}
void PrepareNativeReturnCentre(){
    if(!(g_native_return_links&&g_native_return_links->Pending())&&!OwnedNativeReturnPending())return;
    if(std::lround(g_frame_w*app::AspectWiden())!=long(g_frame_w)){
        const auto header=g_state.rt.header?g_state.rt.header:g_state.zs.header;
        if(header)ReadNativeReturnData(header,20);
    }
}
float FrameCentreShift() {
    float dx = float(std::lround(g_frame_w * app::AspectWiden()) - long(g_frame_w)) * 0.5f;
    if (dx == 0) return 0;
    uint32_t w = 0, h = 0;
    gpu::SurfaceSize(g_state.rt.header ? g_state.rt : g_state.zs, w, h);
    return w == g_frame_w && h == g_frame_h ? dx : 0;
}

constexpr uint32_t kVscCount = 192;
// Where that shift lands, read off the vertex programs this title really ran - the renderer's own translations
// in out/build/verbose/cap*/*/vs_*.hlsl and the constants dumped beside them in frame.txt:
//  - world: oPos = dot(v0, c[129..132]), then oPos.xyz *= c[97].xyz, then oPos.xyz = oPos.xyz / oPos.w +
//    c[98].xyz. c97 was (320, -224, ...) and c98 (320.031, 240.031, ...): the engine's own copy of the viewport
//    fold the XDK writes to c[58] and c[59]. Its horizontal centre is c98.x.
//  - 2D and HUD: oPos = dot(v0, c[121..124]) and nothing more, never touching c[97] or c[98]. c25 to c28
//    (hardware 121 to 124) held (640,0,0,0.03125) (0,448,0,16.0312) (0,0,z,0) (0,0,0,1) in all 1770 captured
//    draws: unit screen coordinates to console pixels by dp4, with every quad's w at 1, so its horizontal
//    translation is c25.w. The 2D batcher (guest sub_001D9ED0) also pushes its model matrix to c65 to c68, but
//    no program reads that as a position transform, so it is left alone.
// Of the six programs captured, three read the fold and three read the screen matrix and none read both, so a
// draw is shifted once or not at all.
constexpr uint32_t kVscFoldOffset = 98;  // the engine's viewport offset, horizontal in .x
constexpr uint32_t kVscScreen = 121;     // the 2D unit to pixel matrix, horizontal in .w

// a constant has just been stored: centre it when it is the horizontal translation into console pixels
void CentreVsConstant(uint32_t r) {
    if (r != kVscFoldOffset && r != kVscScreen) return;
    float dx = FrameCentreShift();
    if (dx == 0) return;
    const float& x = g_state.vsc[r][r == kVscFoldOffset ? 0 : 3];
    Set(x, x + dx);
}

// the vertex shader constants of one inline push packet: [kVscPush, register + 96, (dwords << 18) | kVscMethod,
// data...]. Both push buffer readers go through here, so the centre shift cannot drift between them.
constexpr uint32_t kVscPush = 0x41EA4;
constexpr uint32_t kVscMethod = 0xB80;
// Source storage is guest RAM; destination is host-owned State, so they cannot
// overlap. Preserve the reference loop for unsigned register wrapping.
bool CopyVsConstantRange(uint32_t reg, uint32_t n, uint32_t data) {
    if (reg >= kVscCount - 1 || n < 8) return false;
    temp_recomp::WriteConstantVectorRange(reg, n / 4, kVscCount,
        [&](uint32_t first, uint32_t count) {
            auto* destination = &g_state.vsc[first];
            const size_t bytes = size_t(count) * sizeof(*destination);
            std::memcpy(const_cast<std::array<float,4>*>(destination), HostPtr(data), bytes);
            g_state.Mark(destination, bytes);
        }, [](uint32_t index) { CentreVsConstant(index); });
    return true;
}
// Native typed records have already proved their complete,nonwrapping range.
// CPU source storage and host State are disjoint. One copy/dirty-range update
// replaces per-vector work;only the inherited two fixup registers need math.
void StoreNativeUniformVectors(uint32_t first,uint32_t words,uint32_t data){
    auto*destination=const_cast<std::array<float,4>*>(&g_state.vsc[first]);
    const size_t bytes=size_t(words)*4;std::memcpy(destination,HostPtr(data),bytes);g_state.Mark(destination,bytes);
    const uint32_t count=words/4;
    if(first<=kVscFoldOffset&&kVscFoldOffset-first<count)CentreVsConstant(kVscFoldOffset);
    if(first<=kVscScreen&&kVscScreen-first<count)CentreVsConstant(kVscScreen);
    g_inline_constants.Observe(first,words);
}
uint32_t ConsumeNativeUniformRecord(uint32_t p,uint32_t end){
    if(end<p||end-p<12)throw std::runtime_error("Truncated native uniform record");
    if(R32(p)!=TEMP_UNIFORM_RECORD_KIND)throw std::runtime_error("Invalid native uniform record kind");
    const uint32_t first=R32(p+4),words=R32(p+8);
    const size_t bytes=temp_uniform_record_bytes(first,words,kVscCount);
    if(!bytes||(words&3)||bytes>end-p)throw std::runtime_error("Invalid native uniform record");
    StoreNativeUniformVectors(first,words,p+12);return p+uint32_t(bytes);
}

void StoreVsConstants(uint32_t reg, uint32_t n, uint32_t data) {
    if (CopyVsConstantRange(reg,n,data)) return;
    for (uint32_t i = 0; i + 4 <= n; i += 4) {
        uint32_t r = reg + i / 4;
        if (r >= kVscCount) continue;
        Load(g_state.vsc[r], data + i * 4);
        CentreVsConstant(r);
    }
}

bool g_own_constants = false;  // D3DSCM_NORESERVEDCONSTANTS: c-38 and c-37 are the title's

// c-38 and c-37 hold the viewport scale and offset, as D3D_GetViewportOffsetAndScale computes them
void UpdateViewportConstants() {
    auto& v = g_state.viewport;
    Set(g_state.zscale, ZScale(g_state.zs));
    float hw = v.w * 0.5f, hh = v.h * 0.5f;
#if TEMP_SOURCE_DEVICE
    // Older native ss_offset holds the separate emitted fixed raster origin.
    // The library's own c-37 is the hardware viewport offset it emits before
    // programmed draws, origin included: AliasViewportOffset3925 publishes it.
    const float program_offset_x=0,program_offset_y=0;
#else
    const float program_offset_x=g_state.ss_offset_x,program_offset_y=g_state.ss_offset_y;
#endif
    if (!g_own_constants) {
        Set(g_state.vsc[58], {hw, -hh, (v.max_z - v.min_z) * g_state.zscale, 0});
        Set(g_state.vsc[59], {v.x + program_offset_x + hw + FrameCentreShift(), v.y + program_offset_y + hh,
                              v.min_z * g_state.zscale, 0});
    }
#if !TEMP_SOURCE_DEVICE  // where the original SetViewport stores it
    // the viewport as the library's SetViewport stores it, for inlined readers
    if (XDK_CDevice_Viewport != xdk::kUnknown) {
        uint32_t p = kDevice + XDK_CDevice_Viewport;
        W32(p, v.x);
        W32(p + 4, v.y);
        W32(p + 8, v.w);
        W32(p + 12, v.h);
        std::memcpy(HostPtr(p + 16), &v.min_z, 4);
        std::memcpy(HostPtr(p + 20), &v.max_z, 4);
    }
#endif
}

#if TEMP_SOURCE_DEVICE
// The hardware keeps NV097_SET_VIEWPORT_OFFSET in transform constant 59, which
// programs read as c-37. Before programmed draws the older library emits the
// viewport centre plus its screen origin there, so title programs place
// geometry on the same subpixel grid as fixed-function draws; a coplanar fixed
// decal over a programmed surface depends on that. X and Y only: Z and W stay
// as the viewport publishes them.
void AliasViewportOffset3925(uint32_t method, uint32_t bits) {
    if (g_own_constants || (method != 0xa20 && method != 0xa24)) return;
    auto c = g_state.vsc[59];
    if (method == 0xa20) c[0] = std::bit_cast<float>(bits) + FrameCentreShift();
    else c[1] = std::bit_cast<float>(bits);
    if (std::memcmp(&c, &g_state.vsc[59], sizeof(c))) Set(g_state.vsc[59], c);
}
#endif

// Called with g_lock held. Only CPU mappings/native state marks occur under
// backing leases;fixed-program capture/publication happens after their release.
bool g_native_projection_ready=false;
const xdk::ProjectionDeviceLayout& NativeProjectionLayout(){
    XDK_REQUIRE("native projection",XDK_DATA(D3D_DirtyFlags),XDK_DATA(D3D_RenderState),
        XDK_KEY(CDevice_Size),XDK_KEY(CDevice_Transforms),XDK_KEY(CDevice_Flags),
        XDK_KEY(CDevice_ProjectionNear),XDK_KEY(CDevice_ProjectionFar),XDK_KEY(CDevice_FvfDepthLimit),
        XDK_KEY(CDevice_AdjustedProjection),XDK_KEY(CDevice_Viewport),XDK_KEY(CDevice_SuperSampleX),
        XDK_KEY(CDevice_SuperSampleY),XDK_KEY(CDevice_ZScale),XDK_KEY(DirtyFlags_TransformView),
        XDK_KEY(DirtyFlags_TransformProjection),XDK_KEY(DirtyFlags_TransformTexture),XDK_KEY(DirtyFlags_TransformWorld));
    static const xdk::ProjectionDeviceLayout layout{kDevice,XDK_CDevice_Size,kDevTransforms,XDK_CDevice_Flags,
        XDK_CDevice_ProjectionNear,XDK_CDevice_ProjectionFar,XDK_CDevice_FvfDepthLimit,XDK_CDevice_AdjustedProjection,
        XDK_CDevice_Viewport,kDevSuperX,kDevSuperY,kDevZScale,kDirtyFlags,kRenderState+gpu::kRsZEnable*4,
        {XDK_DirtyFlags_TransformView,XDK_DirtyFlags_TransformProjection,
         XDK_DirtyFlags_TransformTexture,XDK_DirtyFlags_TransformTexture,XDK_DirtyFlags_TransformTexture,XDK_DirtyFlags_TransformTexture,
         XDK_DirtyFlags_TransformWorld,XDK_DirtyFlags_TransformWorld,XDK_DirtyFlags_TransformWorld,XDK_DirtyFlags_TransformWorld}};
    return layout;
}
const xdk::ViewportRequestLayout& NativeViewportLayout(){
    XDK_REQUIRE("native viewport",XDK_KEY(CDevice_RenderWidth),XDK_KEY(CDevice_RenderHeight),
        XDK_KEY(CDevice_ScissorCount),XDK_KEY(CDevice_ScissorExclusive),XDK_KEY(CDevice_DepthBoundsFixed),
        XDK_KEY(CDevice_DepthBoundsProgram),XDK_KEY(CDevice_DepthBoundsControl),XDK_KEY(CDevice_ScreenSpaceOffset),XDK_KEY(CDevice_VertexShader));
    static const xdk::ViewportRequestLayout layout{NativeProjectionLayout(),kDevRenderTarget,kDevBackBuffer,kDevFrontBuffer,
        XDK_CDevice_RenderWidth,XDK_CDevice_RenderHeight};
    return layout;
}
const xdk::ScissorDeviceLayout& NativeScissorLayout(){
    XDK_REQUIRE("native scissors",XDK_KEY(CDevice_Scissors));
    const auto&d=NativeProjectionLayout();
    static const xdk::ScissorDeviceLayout layout{kDevice,d.bytes,XDK_CDevice_Scissors,XDK_CDevice_ScissorCount,XDK_CDevice_ScissorExclusive,
        d.viewport,d.super_x,d.super_y,XDK_CDevice_RenderWidth,XDK_CDevice_RenderHeight};return layout;
}
void RequireNativeViewportAdapterLayout(){
    static const bool checked=[] {
    const auto&r=NativeViewportLayout();xdk::RequireViewportRequestLayout(r);const auto&d=r.projection;
    const std::array<std::pair<uint32_t,uint32_t>,7>extra={{{XDK_CDevice_ScissorCount,4},{XDK_CDevice_ScissorExclusive,4},
        {XDK_CDevice_DepthBoundsFixed,8},{XDK_CDevice_DepthBoundsProgram,8},{XDK_CDevice_DepthBoundsControl,4},
        {XDK_CDevice_ScreenSpaceOffset,8},{XDK_CDevice_VertexShader,4}}};
    const std::array<std::pair<uint32_t,uint32_t>,15>core={{{d.transforms,640},{d.adjusted,64},{d.viewport,24},
        {d.flags,4},{d.near_depth,4},{d.far_depth,4},{d.inverse_far,4},{d.super_x,4},{d.super_y,4},{d.z_scale,4},
        {r.render_target,4},{r.back_buffer,4},{r.front_buffer,4},{r.full_width,4},{r.full_height,4}}};
    auto overlap=[](auto a,auto b){return a.first<b.first+b.second&&b.first<a.first+a.second;};
    for(unsigned i=0;i<extra.size();++i){const auto cell=extra[i];
        if((cell.first&3)||cell.first>=d.bytes||cell.second>d.bytes-cell.first)throw std::invalid_argument("Unknown native viewport adapter field");
        for(auto other:core)if(overlap(cell,other))throw std::invalid_argument("Native viewport adapter field overlaps core state");
        for(unsigned j=0;j<i;++j)if(overlap(cell,extra[j]))throw std::invalid_argument("Native viewport adapter fields overlap");
    }
    return true;
    }();
    (void)checked;
}
struct NativeProjectionMemory {
    mem::BackingLease&backing;uint16_t precision;bool fixed_requested=false,viewport_requested=false;
    NativeProjectionMemory(mem::BackingLease&lease,uint16_t pc):backing(lease),precision(pc){
        const auto&l=NativeProjectionLayout();RequireNativeViewportAdapterLayout();
        Require(kDevice,l.bytes);Require(kDevicePtr,4);Require(kDirtyFlags,4);Require(kRenderState,gpu::kRsMax*4);
        if(R32(kDevicePtr)!=kDevice)throw std::invalid_argument("Native projection device identity changed");
        const auto shader=Dev(XDK_CDevice_VertexShader);if(shader)Require(shader,8);
    }
    void Require(uint32_t p,uint32_t bytes){if(!p||!backing.Contains(p,bytes))throw std::invalid_argument("Native projection span is not mapped");}
    uint32_t Read(uint32_t p){return R32(p);}void Write(uint32_t p,uint32_t v){W32(p,v);}
    static uint32_t Canonical(uint32_t p){const auto physical=mem::PhysicalFromVirtualInline(p);return physical==p?p:mem::kContiguousBase+physical;}
    uint32_t Span(uint32_t p,uint32_t bytes){Require(p,bytes);auto span=temp_recomp::Normalize64MiBAddressSpan(p,bytes,Canonical);
        if(!span)throw std::invalid_argument("Native projection span crosses backing windows");return *span;}
    void ValidateMatrix(uint32_t source){Span(source,64);Span(kDevice+kDevTransforms,640);}
    void ValidateViewportSurface(){const auto&l=NativeViewportLayout();auto surface=Dev(l.render_target);
        if(surface==Dev(l.back_buffer))surface=Dev(l.front_buffer);Require(surface,20);}
    void ValidateViewportRequest(uint32_t request){if(request){Span(request,24);ValidateViewportSurface();}}
    void CopyForward64(uint32_t destination,uint32_t source){const auto to=Span(destination,64),from=Span(source,64);
        xdk::CopyProjectionMatrixForward(HostPtr(to),HostPtr(from));}
    void PublishMatrix(unsigned type,uint32_t p){Load(*xdk::NativeTransform(g_state.transforms,type),p);}
    void NotifyFixedSystem(){fixed_requested=true;}
    void ValidateScissorRequest(uint32_t count,uint32_t source){
        if(count>8)throw std::invalid_argument("Native scissor count exceeds eight regions");
        xdk::RequireScissorLayout(NativeScissorLayout());if(count)Span(source,count*16);
    }
    void PublishScissors(const xdk::ScissorPublication&p){
        g_inline_surface_clip.Api(g_state_data,g_compat_simple,p.window);
        g_inline_window_clip.Api(g_compat_simple,p,Read(kDevice+XDK_CDevice_RenderWidth),Read(kDevice+XDK_CDevice_RenderHeight));
        Set(g_state.scissor_count,p.count);Set(g_state.scissor_exclusive,uint32_t(p.exclusive!=0));
        for(unsigned n=0;n<p.count*4;++n)Set(g_state.scissors[n],p.logical[n]);
    }
    void PublishScreenOffsetBank(uint32_t x,uint32_t y){
        Set(g_state.ss_offset_x,std::bit_cast<float>(x));Set(g_state.ss_offset_y,std::bit_cast<float>(y));
    }
    void PublishViewportBank(uint32_t p){gpu::Viewport v{Read(p),Read(p+4),Read(p+8),Read(p+12),
        std::bit_cast<float>(Read(p+16)),std::bit_cast<float>(Read(p+20))};Set(g_state.viewport,v);}
    void ResetScissors(){const auto&l=NativeProjectionLayout();
        xdk::ScissorPublication p;p.single_window=true;
        g_inline_window_clip.Api(g_compat_simple,p,Read(kDevice+XDK_CDevice_RenderWidth),Read(kDevice+XDK_CDevice_RenderHeight));
        for(unsigned n=0;n<4;++n)p.window[n]=xdk::RoundedViewportCoordinate(Read(kDevice+l.viewport+n*4),Read(kDevice+(n%2?l.super_y:l.super_x)),precision);
        g_inline_surface_clip.Api(g_state_data,g_compat_simple,p.window);
        SetDev(XDK_CDevice_ScissorCount,0);SetDev(XDK_CDevice_ScissorExclusive,0);Set(g_state.scissor_count,0);Set(g_state.scissor_exclusive,0);
    }
    void PublishViewport(){const auto&l=NativeProjectionLayout();xdk::ViewportPublicationInputs in;
        for(unsigned n=0;n<6;++n)in.viewport[n]=Dev(l.viewport+n*4);
        for(unsigned n=0;n<2;++n){in.offset[n]=Dev(XDK_CDevice_ScreenSpaceOffset+n*4);
            in.program_bounds[n]=Dev(XDK_CDevice_DepthBoundsProgram+n*4);in.fixed_bounds[n]=Dev(XDK_CDevice_DepthBoundsFixed+n*4);}
        in.super_x=Dev(l.super_x);in.super_y=Dev(l.super_y);in.z_scale=Dev(l.z_scale);
        in.near_depth=Dev(l.near_depth);in.inverse_far=Dev(l.inverse_far);in.device_flags=Dev(l.flags);
        const auto shader=Dev(XDK_CDevice_VertexShader);in.shader_flags=shader?Read(shader+4):0;
        in.bound_control=Dev(XDK_CDevice_DepthBoundsControl);in.z_enable=Read(l.z_enable);
        in.multisample=Read(kRenderState+gpu::kRsMultiSampleAntiAlias*4);in.precision=precision;
        const auto publication=xdk::PlanViewportPublication(in);
        for(unsigned n=0;n<2;++n){
            if(publication.program_bounds_written)SetDev(XDK_CDevice_DepthBoundsProgram+n*4,publication.program_bounds[n]);
            if(publication.fixed_bounds_written)SetDev(XDK_CDevice_DepthBoundsFixed+n*4,publication.fixed_bounds[n]);
        }
        // Native renderer already takes a typed viewport and its established
        // PC coordinate convention. These library cache/vector calculations
        // preserve CPU interoperability without sending source GPU methods.
        viewport_requested=true;
    }
};
void RefreshProjectionFixedSystem(uint16_t precision){
    if(!g_native_projection_ready)return;
    const auto shader=Dev(XDK_CDevice_VertexShader);if(shader&&(R32(shader+4)&2))::RefreshNativeProjectionFixedProgram(precision);
}
template<class Apply>
void CommitNativeProjection(X86Context&ctx,Apply apply){
    bool fixed=false,viewport=false;
    {mem::BackingLease backing;NativeProjectionMemory memory(backing,ctx.fcw);apply(memory);
        fixed=memory.fixed_requested;viewport=memory.viewport_requested;}
    if(fixed)RefreshProjectionFixedSystem(ctx.fcw);
    if(viewport)UpdateViewportConstants();
}
void UpdateNativeDepthMode(X86Context&ctx,uint32_t previous,uint32_t value){
    if(!g_native_projection_ready||(previous!=2&&value!=2))return;
    CommitNativeProjection(ctx,[&](auto&m){xdk::UpdateAdjustedDeviceProjection(NativeProjectionLayout(),m,ctx.fcw);m.NotifyFixedSystem();});
    CommitNativeProjection(ctx,[&](auto&m){m.PublishViewport();});
}
void InitializeNativeProjectionMatrices(X86Context&ctx){
    for(unsigned type=0;type<10;++type){const auto p=kDevice+kDevTransforms+type*64;
        for(unsigned n=0;n<16;++n)W32(p+n*4,n%5?0:0x3f800000);Load(*xdk::NativeTransform(g_state.transforms,type),p);}
    CommitNativeProjection(ctx,[&](auto&m){xdk::UpdateDeviceTransform(NativeProjectionLayout(),m,1,kDevice+kDevTransforms+64,ctx.fcw);});
}


// Preserve all source-method bookkeeping at the compatibility boundary. The
// renderer receives only its named inputs; unconsumed methods stay available
// here without being duplicated in every CPU/render state snapshot.
void SetSimple(uint32_t method, uint32_t value) {
    if ((method & 3) || method / 4 >= g_compat_simple.size()) return;
    g_compat_simple[method / 4] = value;
    if (auto* field = xdk::simple::NativeField(const_cast<gpu::DrawControls&>(g_state.controls), method))
        Set(*field, value);
}

void ApplyNativeTextureFactor(uint32_t value) {
    XDK_REQUIRE("native texture factor",XDK_KEY(CDevice_PixelShader),XDK_KEY(CDevice_Size));
    if((XDK_CDevice_PixelShader&3)||XDK_CDevice_Size<4||XDK_CDevice_PixelShader>XDK_CDevice_Size-4)
        throw std::invalid_argument("Invalid native texture-factor shader field");
    // The library writes all sixteen C0/C1 colours only while its API pixel
    // selection is fixed. Raw programs still consume those hardware colours.
    if(Dev(XDK_CDevice_PixelShader))return;
    auto& colors=const_cast<gpu::DrawControls::CombinerColors&>(g_state.controls.combiner);
    if(std::any_of(colors.c0.begin(),colors.c0.end(),[&](uint32_t c){return c!=value;})||
       std::any_of(colors.c1.begin(),colors.c1.end(),[&](uint32_t c){return c!=value;})){
        colors.c0.fill(value);colors.c1.fill(value);g_state.Mark(&colors,sizeof(colors));
    }
    std::fill_n(g_compat_simple.begin()+xdk::simple::kMPsConstant0/4,16,value);
}

uint32_t NativeDeferredRenderStateMask(uint32_t rs){
    if(rs<gpu::kRsDeferredFirst||rs>=gpu::kRsComplexFirst)
        throw std::invalid_argument("Deferred render-state index is outside its original table");
#if HAS_D3D_DeferredRenderStateDirty
    XDK_REQUIRE("native deferred render-state masks",XDK_DATA(D3D_DeferredRenderStateDirty));
    const auto address=SYM(D3D_DeferredRenderStateDirty)+rs*4;
    mem::BackingLease lease;if(!lease.Contains(address,4))throw std::invalid_argument("Unmapped deferred-state dirty mask");
    return R32(address);
#else
    throw std::invalid_argument("Deferred render-state masks unavailable;rescan the SDK library");
#endif
}
void SetComplex(uint32_t rs, uint32_t v) {
    if(rs==gpu::kRsTextureFactor)ApplyNativeTextureFactor(v);
    // Original, un-replaced setters may have updated this CPU table directly.
    // Read the coupled requested state exactly where the original setter does.
    const auto peer=rs==gpu::kRsCullMode?R32(kRenderState+gpu::kRsFrontFace*4):
        rs==gpu::kRsFrontFace?R32(kRenderState+gpu::kRsCullMode*4):0;
    g_inline_raster.ApiWrite(rs,v,peer);
    g_inline_specular.ApiWrite(rs);
    if(rs==gpu::kRsFogColor)g_inline_fog.WriteColour(v);  // the setter's command, sent now
    if(rs==gpu::kRsPsTextureModes){g_compat_simple[0x1e70/4]=v;Set(g_state.pixel_texture,xdk::DecodePixelTextureModes(v));}
    Set(g_state.rs[rs], v);
    W32(kRenderState + rs * 4, v);
}

// The library's default render and texture stage states; its pushes land in the scratch buffer
void ApplyDefaultStates(X86Context& ctx) {
#if HAS_D3D_InitDefaultState
    GUEST_CALL(D3D_InitDefaultState, ctx, {});
#else
    (void)ctx;
    LOG_FIRST(1, "d3d: the image has no D3D_InitDefaultState, default states were not applied");
#endif
}

#include "xdk/presentation_3925.inc"

constexpr bool kVBlank = XDK_CDevice_VBlankCount != xdk::kUnknown && XDK_CDevice_VBlankEvent != xdk::kUnknown &&
                         XDK_CDevice_VBlankCallback != xdk::kUnknown;

temp_recomp::ManagedWorkerLifetime g_vertical_blank_worker;

struct VerticalBlankHost {
    X86Context& context;
    struct EmptyScope {};

    static uint32_t AllocateCallbackInfo() { return mem::AllocSystem(12); }
    static void FreeCallbackInfo(uint32_t address) { mem::FreeSystem(address); }

    static auto EnterGuestExecution() {
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
        return guest_execution::Enter();
#else
        return EmptyScope{};
#endif
    }
    static auto EnterCallback() {
#if TEMP_NATIVE_DEVICE_RELEASE_5849
        return NativeDeviceCallbackScope{};
#else
        return EmptyScope{};
#endif
    }

    static uint32_t ReadCount() { return Dev(XDK_CDevice_VBlankCount); }
    static uint32_t ReadSwaps() { return Dev(kDevSwapCount); }
    static void WriteCount(uint32_t count) { SetDev(XDK_CDevice_VBlankCount, count); }
#if XDK_VBlank_RecordVersion == 3925
    static void PublishField(bool field) {
        kernel::PublishNativeDisplayField(field);
        PulseSourcePresentation3925(field);
    }
#endif
#if XDK_VBlank_RecordVersion != 3925 && !TEMP_LATER_SOURCE_DEVICE
    // The swaps of the other devices wait for blanks themselves.
    static auto Period() { return temp_recomp::TitleDisplayPhase().Period(); }
    static auto Correction(temp_recomp::DisplayPhase::Clock::time_point next) {
        return temp_recomp::TitleDisplayPhase().Correction(next);
    }
#endif
    // when each blank came, for the flip of a swap made after it
    static void Blank(temp_recomp::DisplayPhase::Clock::time_point at) { temp_recomp::TitleDisplayPhase().Blank(at); }
    static ObjectRef Event() { return FromPointer(kDevice + XDK_CDevice_VBlankEvent); }
    static void Signal(const ObjectRef& event) { SetEvent(*event); }
    static void Reset(const ObjectRef& event) { ResetEvent(*event); }

    static uint32_t ReadCallback() {
#if XDK_VBlank_RecordVersion == 3925 && XDK_VertexShader_RecordVersion == 3925
        // The source flip can wait for a field while a guest GPU flush holds
        // the graphics lock. Sample the callback under the backing lease.
        return AccessPresentation3925(kDevice, [](auto& memory) {
            return memory.Read(XDK_CDevice_VBlankCallback);
        });
#else
        // Swap waits for its frame, and for a blank when the display mode changes, under the graphics lock.
        // Blanks go on meanwhile: titles measure time by counting them.
        const mem::BackingLease lease;
        return Dev(XDK_CDevice_VBlankCallback);
#endif
    }
    static void WriteCallbackInfo(uint32_t address, uint32_t count, uint32_t swaps, bool showed_frame) {
        W32(address, count);
        W32(address + 4, swaps);
        W32(address + 8, showed_frame);
    }
    void Call(uint32_t callback, uint32_t argument) { CallGuest(context, callback, {argument}); }
    static void WaitBeforeReset() {
        // The guest can clear its event word without updating the host object.
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
        const guest_execution::Park parked;
#endif
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
};

void VerticalBlank(X86Context& ctx, std::stop_token stop) {
    VerticalBlankHost host{ctx};
    xdk::RunNativeVerticalBlank<XDK_VBlank_RecordVersion == 3925>(stop, host);
}


void InitializeVerticalBlank() {
    if (!kVBlank) return;
    if (kernel::ShutdownRequested()) throw kernel::ShutdownCancellation{};
    const auto initialize_event = [] {
        xdk::InitializeVerticalBlankEvent<XDK_VBlank_RecordVersion == 3925>(
            kDevice, XDK_CDevice_VBlankEvent, SetDev);
    };
    const auto launch = [](std::stop_token stop) {
        return StartManagedHostThread("vertical blank", [stop](X86Context& ctx) {
            try {
                VerticalBlank(ctx, stop);
            } catch (const kernel::ShutdownCancellation&) {
                if (!kernel::ShutdownRequested()) {
                    LOGE("Unexpected native vertical blank cancellation");
                    kernel::Shutdown(1);
                }
            } catch (const std::exception& error) {
                LOGE("Native vertical blank failed: %s", error.what());
                kernel::Shutdown(1);
            } catch (...) {
                LOGE("Native vertical blank failed");
                kernel::Shutdown(1);
            }
        });
    };
    if (!g_vertical_blank_worker.Start(initialize_event, launch))
        throw std::logic_error("The previous vertical blank worker is still retiring");
}

}  // namespace

const gpu::State& State() { return g_state; }
temp_recomp::GuestRecursiveMutex& Lock() { return g_lock; }

unsigned NativeAttributeBatchPolicy() {
    static const unsigned policy=[] {
        const char* batch=std::getenv("TEMP_RECOMP_NATIVE_ATTRIBUTE_BATCHES");
        const auto attributes=temp_recomp::RuntimeVertexAttributePolicy();
        const bool active=batch&&std::strcmp(batch,"1")==0&&attributes==temp_recomp::VertexAttributePolicy::NativeRequired;
        if(active)LOGR("native attribute batch scopes enabled");
        return active?(1u|(diag::Perf()?2u:0u)):0u;
    }();
    return policy;
}
bool NativeAttributeBatchesEnabled(){return (NativeAttributeBatchPolicy()&1)!=0;}
void RecordNativeAttributeBatch(uint32_t site,uint32_t planned_calls) {
    if(diag::Perf())temp_recomp::g_native_attribute_batch_traffic.Record(site,planned_calls);
}
void StopGpuCallbacks() {
    g_vertical_blank_worker.RequestStop();
#if XDK_VertexShader_RecordVersion == 3925
    StopSourcePresentation3925();
#endif
    callback_service::Stop();
    if(XDK_VertexShader_RecordVersion==3925||temp_recomp::UseGpuCompletionRetirement(std::getenv("TEMP_RECOMP_GPU_COMPLETION_RETIREMENT"))||gpu::NativeVisibilityDeliveryEnabled()){
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        if(g_backend)g_backend->StopCompletionRetirement();
    }
}

void StopShaderPreparation() { g_graphics_device.StopShaderPreparation(); }

static constexpr uint32_t kD3dInvalidCall = 0x8876086cu;
static constexpr uint32_t kD3dOutOfMemory = 0x8007000eu;
static constexpr uint32_t kD3dNotAvailable = 0x8876086a;  // D3DERR_NOTAVAILABLE

static bool EnsureNativeBackend(uint32_t width, uint32_t height) {
    if (g_backend) return true;
    g_native_cache_failure = nullptr;
    const bool ready = g_graphics_device.Ensure(width, height,
        [] { return gpu::CreateBackend(nullptr, nullptr, std::make_unique<xdk::NativeSurfaceEpochSource>()); },
        [](std::unique_ptr<gpu::Backend> backend) {
            if constexpr (kRenderThread)
                return gpu::CreateThreadedBackendWithStreams(std::move(backend),
                    std::make_unique<xdk::NativePaletteSource>(), std::make_unique<xdk::NativeImageSource>(),
                    std::make_unique<xdk::NativeSurfaceSource>(), std::make_unique<xdk::NativeStreamSource>());
            return backend;
        });
    if (!ready) LOGE("d3d: renderer init failed");
    return ready;
}

}  // namespace d3d

namespace d3d {void ConfigureUniformCallCapture();void ConfigureDynamicRows();}
using namespace d3d;

#include "xdk/device_3925.inc"
#include "xdk/device_4134.inc"
#include "xdk/push_buffer_5849.inc"

// device

#include "device_release_entry.inc"

#if XDK_VBlank_RecordVersion != 3925 && !TEMP_LATER_SOURCE_DEVICE
#if HAS_Direct3D_EnumAdapterModes
// The library's own list of modes, its 60 Hz ones with GameInfo::refresh_rate
X86_EXTERN_FUNC(GUEST_ORIG(Direct3D_EnumAdapterModes));
X86_FUNC(GUEST(Direct3D_EnumAdapterModes)) {
    const uint32_t mode = R32(ctx.esp + 12);
    GUEST_ORIG(Direct3D_EnumAdapterModes)(ctx, base);
    const temp_recomp::FramePause::GuestEntry entry;
    if (!ctx.eax && app::kGame.refresh_rate && R32(mode + 8) == 60) W32(mode + 8, app::kGame.refresh_rate);
}
#endif
// Refreshes come at the rate of the mode the title asks CreateDevice for
// FullScreen_RefreshRateInHz and FullScreen_PresentationInterval of D3DPRESENT_PARAMETERS
static void SetRefreshRate(uint32_t parameters) {
    const uint32_t rate = R32(parameters + 0x2C), interval = R32(parameters + 0x30);
    temp_recomp::TitleDisplayPhase().Refreshes(rate && rate == app::kGame.refresh_rate ? rate : 60);
    temp_recomp::TitleDisplayPhase().ShowsAtBlank(!(interval & 0x80000000u));
}
#endif

#if TEMP_NATIVE_DEVICE_RELEASE_5849
namespace {

struct DeviceCreateHost5849 {
    X86Context& ctx;
    static constexpr auto release_layout = kNativeReleaseLayout;
    static constexpr uint32_t device = kDevice;
    static constexpr uint32_t publication = kDevicePtr;

    static uint32_t ReadWord(uint32_t address) { return R32(address); }
    static void WriteWord(uint32_t address, uint32_t word) { W32(address, word); }
    static void* DeviceBytes() { return HostPtr(device); }
    static void ResetPush() { ScratchPush(); }
    static bool EnsureRenderer(uint32_t width, uint32_t height) { return EnsureNativeBackend(width, height); }
    static void RetireRenderer() { g_graphics_device.Retire(); }
    static void RestoreTarget(uint32_t header, bool depth) { RestoreNativeHeldFramebuffer(header, depth); }
    void FinishRetirement(std::unique_lock<temp_recomp::GuestRecursiveMutex>& lock) { FinishDeviceRetirement(lock, ctx); }

    static auto FenceLayout() {
        return xdk::SourceFenceLayout(XDK_VertexShader_RecordVersion, XDK_CDevice_Size,
                                      XDK_CDevice_Time, kDevPush, kDevThreshold, XDK_CDevice_FenceReport);
    }

    static void PrepareFrame(const temp_recomp::DevicePresentation5849& present,
                             uint32_t parameters, uint32_t color_format) {
        ReleaseNativeSourceFences();
        g_buffer_copy_format = g_buffer_copy_pitch = 0;
        g_buffer_copy_operation = 3; // Initial NV09F SRCCOPY setup.
        g_frame_w = present.width;
        g_frame_h = present.height;
        LOGI("d3d: CreateDevice %ux%u format %X buffers %u depth %u format %X interval %X flags %X",
             present.width, present.height, present.format, present.back_buffers, present.auto_depth,
             present.depth_format, present.interval, R32(parameters + 0x28));
        SetRefreshRate(parameters);
        g_native_projection_ready = false;
        g_scanout_format = color_format;
        g_framebuffer_mode.Publish(present.width, present.height, color_format);
    }

    static void PublishBindings() {
        SetDev(kDevRenderTarget, g_buffers[1]);
        SetDev(kDevDepth, g_depth);
        SetDev(kDevBackBuffer, g_buffers[1]);
        SetDev(kDevFrontBuffer, g_buffers[1]);
    }

    static void ReportRefreshFailure(const std::runtime_error& error) {
        LOGE("d3d: vertical blank startup failed: %s", error.what());
    }

    void Initialize(const temp_recomp::DevicePresentation5849& present,
                    PendingSourceFenceStorage& source_fences, bool& starting_refresh) {
        const auto w = present.width, h = present.height;
        g_state_data = gpu::State{}; g_native_draw_state.InvalidatePublication();  // every block marked
    g_direct_inputs = {};
        g_immediate_shader_views.Clear();
        g_shader_bindings.Reset();g_inline_vertex_program.Reset();g_inline_vertex_program_cache.Reset();g_inline_vertex_selection.Reset();g_inline_vertex_inputs.Reset();g_indexed_carryover.Invalidate();
        g_inline_pixel_program.Reset();g_inline_raster.Reset();g_inline_fog.ResetDevice();g_inline_specular.Reset();g_inline_texcoords.Reset();g_inline_lighting.Reset();g_inline_clear.Reset();g_inline_window_clip.Reset();g_inline_surface_clip.Reset();g_inline_textures.Reset();g_inline_constants.Reset();g_compat_simple.fill(0);
        g_fvf_system_programs.Reset();
        Set(g_state.viewport, {0, 0, w, h, 0.0f, 1.0f});
        float one = 1.0f, zs = ZScale(SurfaceOf(g_depth));
        std::memcpy(HostPtr(kDevice + kDevSuperX), &one, 4);
        std::memcpy(HostPtr(kDevice + kDevSuperY), &one, 4);
        std::memcpy(HostPtr(kDevice + kDevZScale), &zs, 4);
        if(g_depth){const auto depth=SurfaceOf(g_depth);const auto metadata=xdk::DescribeDepthSurface(depth.format,depth.size);
            if(!metadata)throw std::invalid_argument("Unsupported native initial depth metadata");
            SetDev(XDK_CDevice_DepthPitch,metadata->pitch_bytes);
        }
        // fields the library's init sets that inlined library code and the default states read
        if (XDK_CDevice_AutoDepth != xdk::kUnknown) SetDev(XDK_CDevice_AutoDepth, g_depth);
        if (XDK_CDevice_BackBufferScale != xdk::kUnknown) {
            std::memcpy(HostPtr(kDevice + XDK_CDevice_BackBufferScale), &one, 4);
            std::memcpy(HostPtr(kDevice + XDK_CDevice_BackBufferScale + 4), &one, 4);
        }
        // 60 Hz, widescreen
        if (XDK_CDevice_DisplayFlags != xdk::kUnknown) SetDev(XDK_CDevice_DisplayFlags, 0x400000 | (app::Widescreen() ? 0x10000 : 0));
#if HAS_D3D_FvfShader
        if (XDK_CDevice_VertexShader != xdk::kUnknown) SetDev(XDK_CDevice_VertexShader, SYM(D3D_FvfShader));
#endif
        starting_refresh = true;
        InitializeVerticalBlank();
        starting_refresh = false;
        Set(g_state.rt, SurfaceOf(g_buffers[1]));
        Set(g_state.zs, SurfaceOf(g_depth));
        UpdateViewportConstants();
        SetDev(XDK_CDevice_RenderWidth,w);SetDev(XDK_CDevice_RenderHeight,h);
        InitializeNativeProjectionMatrices(ctx);
        InitializeNativeSourceFences(ctx, source_fences);
        ApplyDefaultStates(ctx);
        g_native_projection_ready=true;
        CommitNativeProjection(ctx,[&](auto&m){xdk::UpdateDeviceViewportRequest(NativeViewportLayout(),m,0,ctx.fcw);});
    }
};

} // namespace



HLE_STDCALL(Direct3D_CreateDevice, 6) {
    d3d::ConfigureDynamicRows();
    d3d::InitializeNativePreparationComparison();
    d3d::CheckNativePreparationConfiguration();
    d3d::CheckNativePrimitiveConfiguration();
    d3d::InitializeNativeStackUniformDirect24();
    d3d::InitializeNativeStackSource();
    InitializeNativeConstantBuffers();
    d3d::ConfigureUniformCallCapture();
    XDK_REQUIRE("d3d", XDK_DATA(D3D_Device), XDK_DATA(D3D_pDevice), XDK_DATA(D3D_DirtyFlags),
                XDK_DATA(D3D_DeferredTextureState), XDK_DATA(D3D_RenderState),
                XDK_DATA(D3D_SimpleRenderStateEncode));
    // A source device reads the stream table only in the SetStreamSource wrapper, which requires it there; a
    // title that links no SetStreamSource (a plain D3D8 5233 demo menu) draws without it.
    if (!TEMP_SOURCE_DEVICE || HAS_D3DDevice_SetStreamSource) XDK_REQUIRE("d3d", XDK_DATA(D3D_Streams));
#if XDK_VertexShader_RecordVersion == 3925
    return CreateDevice3925(ctx,a[3],a[4],a[5]);
#elif TEMP_LATER_SOURCE_DEVICE
    return CreateSourceDevice(ctx,a[3],a[4],a[5]);
#endif
    XDK_REQUIRE("d3d", XDK_KEY(CDevice_Push), XDK_KEY(CDevice_PushThreshold), XDK_KEY(CDevice_BaseVertex),
                XDK_KEY(CDevice_IndexBuffer), XDK_KEY(CDevice_ZScale), XDK_KEY(CDevice_DepthPitch), XDK_KEY(CDevice_SuperSampleX),
                XDK_KEY(CDevice_SuperSampleY), XDK_KEY(CDevice_Transforms), XDK_KEY(CDevice_Textures),
                XDK_KEY(CDevice_RenderTarget), XDK_KEY(CDevice_Depth), XDK_KEY(CDevice_BackBuffer),
                XDK_KEY(CDevice_FrontBuffer), XDK_KEY(CDevice_SwapCount), XDK_KEY(CDevice_Size),
                XDK_KEY(DirtyFlags_Texture), XDK_KEY(TextureState_Stage), XDK_KEY(Stream_Size),
                XDK_KEY(Stream_Stride), XDK_KEY(Stream_Buffer));
    xdk::RequireDepthPitchLayout(XDK_CDevice_Size,XDK_CDevice_DepthPitch);
    std::unique_lock<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    DeviceCreateHost5849 host{ctx};
    return temp_recomp::CreateDevice5849(host,
        {g_native_device_release, g_native_framebuffers, g_buffers, g_depth, g_buffer_count,
         g_scratch_push, g_scratch_size, g_walk, kInitialPushScratchBytes}, lock, a[4], a[5]);
}
#else
HLE_STDCALL(Direct3D_CreateDevice, 6) {
    d3d::ConfigureDynamicRows();
    d3d::InitializeNativePreparationComparison();
    d3d::CheckNativePreparationConfiguration();
    d3d::CheckNativePrimitiveConfiguration();
    d3d::InitializeNativeStackUniformDirect24();
    d3d::InitializeNativeStackSource();
    InitializeNativeConstantBuffers();
    d3d::ConfigureUniformCallCapture();
    XDK_REQUIRE("d3d", XDK_DATA(D3D_Device), XDK_DATA(D3D_pDevice), XDK_DATA(D3D_DirtyFlags),
                XDK_DATA(D3D_DeferredTextureState), XDK_DATA(D3D_RenderState),
                XDK_DATA(D3D_SimpleRenderStateEncode));
    // A source device reads the stream table only in the SetStreamSource wrapper, which requires it there; a
    // title that links no SetStreamSource (a plain D3D8 5233 demo menu) draws without it.
    if (!TEMP_SOURCE_DEVICE || HAS_D3DDevice_SetStreamSource) XDK_REQUIRE("d3d", XDK_DATA(D3D_Streams));
#if XDK_VertexShader_RecordVersion == 3925
    return CreateDevice3925(ctx,a[3],a[4],a[5]);
#elif TEMP_LATER_SOURCE_DEVICE
    return CreateSourceDevice(ctx,a[3],a[4],a[5]);
#endif
    XDK_REQUIRE("d3d", XDK_KEY(CDevice_Push), XDK_KEY(CDevice_PushThreshold), XDK_KEY(CDevice_BaseVertex),
                XDK_KEY(CDevice_IndexBuffer), XDK_KEY(CDevice_ZScale), XDK_KEY(CDevice_DepthPitch), XDK_KEY(CDevice_SuperSampleX),
                XDK_KEY(CDevice_SuperSampleY), XDK_KEY(CDevice_Transforms), XDK_KEY(CDevice_Textures),
                XDK_KEY(CDevice_RenderTarget), XDK_KEY(CDevice_Depth), XDK_KEY(CDevice_BackBuffer),
                XDK_KEY(CDevice_FrontBuffer), XDK_KEY(CDevice_SwapCount), XDK_KEY(CDevice_Size),
                XDK_KEY(DirtyFlags_Texture), XDK_KEY(TextureState_Stage), XDK_KEY(Stream_Size),
                XDK_KEY(Stream_Stride), XDK_KEY(Stream_Buffer));
    xdk::RequireDepthPitchLayout(XDK_CDevice_Size,XDK_CDevice_DepthPitch);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    uint32_t pp = a[4];  // D3DPRESENT_PARAMETERS
    uint32_t w = R32(pp), h = R32(pp + 4), fmt = R32(pp + 8), count = std::max<uint32_t>(R32(pp + 12), 1);
    uint32_t auto_depth = R32(pp + 0x20), depth_fmt = R32(pp + 0x24), interval = R32(pp + 0x30);
    if (!w) w = 640;
    if (!h) h = 480;
    const auto fail = [&](uint32_t result) {
        if (a[5]) W32(a[5], 0);
        return result;
    };
    // The packed surface header encodes width and height in 12 bits each.
    if (w > 4096 || h > 4096) return fail(kD3dInvalidCall);

    const uint32_t color_fmt = gpu::LinearColorFormat(fmt);
    const uint32_t buffer_count = 1 + std::min(count, 2u);
    PendingDeviceBuffers pending;
    if (!g_scratch_push) {
        pending.scratch = mem::AllocContiguous(kInitialPushScratchBytes, 0, UINT32_MAX, mem::kPage);
        if (!pending.scratch) return fail(kD3dOutOfMemory);
    }
    for (uint32_t i = 0; i < buffer_count; ++i) {
        if (!pending.color[i].Allocate(w, h, color_fmt, 4)) return fail(kD3dOutOfMemory);
    }
    if (auto_depth) {
        const uint32_t zf = gpu::LinearDepthFormat(depth_fmt);
        if (!pending.depth.Allocate(w, h, zf, zf == 0x30 || zf == 0x31 ? 2 : 4))
            return fail(kD3dOutOfMemory);
    }
    const auto fence_layout = xdk::SourceFenceLayout(
        XDK_VertexShader_RecordVersion, XDK_CDevice_Size, XDK_CDevice_Time, kDevPush, kDevThreshold, XDK_CDevice_FenceReport);
    if (!pending.source_fences.Allocate(fence_layout)) return fail(kD3dOutOfMemory);
    if (!EnsureNativeBackend(w, h)) return fail(kD3dNotAvailable);

    ReleaseNativeSourceFences();
    g_buffer_copy_format=g_buffer_copy_pitch=0;
    // Native CreateDevice replaces the library's initial NV09F SRCCOPY setup.
    // A later explicit object rebind invalidates this state until set again.
    g_buffer_copy_operation=3;
    g_frame_w = w;
    g_frame_h = h;
    LOGI("d3d: CreateDevice %ux%u format %X buffers %u depth %u format %X interval %X flags %X", w, h, fmt, count,
         auto_depth, depth_fmt, interval, R32(pp + 0x28));
#if XDK_VBlank_RecordVersion != 3925 && !TEMP_LATER_SOURCE_DEVICE
    SetRefreshRate(pp);
#endif
    g_native_projection_ready=false;
    std::memset(HostPtr(kDevice), 0, XDK_CDevice_Size);
    if (pending.scratch) {
        g_scratch_push = std::exchange(pending.scratch, 0);
        g_scratch_size = kInitialPushScratchBytes;
    }
    ScratchPush();

    g_scanout_format=color_fmt;
    g_framebuffer_mode.Publish(w,h,color_fmt);
    g_buffer_count = buffer_count;
    for (uint32_t i = 0; i < g_buffer_count; ++i) g_buffers[i] = pending.color[i].Publish();
    g_depth = pending.depth.Publish();
    W32(kDevicePtr, kDevice);
    g_state_data = gpu::State{}; g_native_draw_state.InvalidatePublication();  // every block marked
    g_direct_inputs = {};
    g_immediate_shader_views.Clear();
    g_shader_bindings.Reset();g_inline_vertex_program.Reset();g_inline_vertex_program_cache.Reset();g_inline_vertex_selection.Reset();g_inline_vertex_inputs.Reset();g_indexed_carryover.Invalidate();
    g_inline_pixel_program.Reset();g_inline_raster.Reset();g_inline_fog.ResetDevice();g_inline_specular.Reset();g_inline_texcoords.Reset();g_inline_lighting.Reset();g_inline_clear.Reset();g_inline_window_clip.Reset();g_inline_surface_clip.Reset();g_inline_textures.Reset();g_inline_constants.Reset();g_compat_simple.fill(0);
    g_fvf_system_programs.Reset();
    Set(g_state.viewport, {0, 0, w, h, 0.0f, 1.0f});
    SetDev(kDevRenderTarget, g_buffers[1]);
    SetDev(kDevDepth, g_depth);
    SetDev(kDevBackBuffer, g_buffers[1]);
    SetDev(kDevFrontBuffer, g_buffers[1]);
    float one = 1.0f, zs = ZScale(SurfaceOf(g_depth));
    std::memcpy(HostPtr(kDevice + kDevSuperX), &one, 4);
    std::memcpy(HostPtr(kDevice + kDevSuperY), &one, 4);
    std::memcpy(HostPtr(kDevice + kDevZScale), &zs, 4);
    if(g_depth){const auto depth=SurfaceOf(g_depth);const auto metadata=xdk::DescribeDepthSurface(depth.format,depth.size);
        if(!metadata)throw std::invalid_argument("Unsupported native initial depth metadata");
        SetDev(XDK_CDevice_DepthPitch,metadata->pitch_bytes);
    }
    // fields the library's init sets that inlined library code and the default states read
    if (XDK_CDevice_AutoDepth != xdk::kUnknown) SetDev(XDK_CDevice_AutoDepth, g_depth);
    if (XDK_CDevice_BackBufferScale != xdk::kUnknown) {
        std::memcpy(HostPtr(kDevice + XDK_CDevice_BackBufferScale), &one, 4);
        std::memcpy(HostPtr(kDevice + XDK_CDevice_BackBufferScale + 4), &one, 4);
    }
    // 60 Hz, widescreen
    if (XDK_CDevice_DisplayFlags != xdk::kUnknown) SetDev(XDK_CDevice_DisplayFlags, 0x400000 | (app::Widescreen() ? 0x10000 : 0));
#if HAS_D3D_FvfShader
    if (XDK_CDevice_VertexShader != xdk::kUnknown) SetDev(XDK_CDevice_VertexShader, SYM(D3D_FvfShader));
#endif
#if HAS_D3D_DirectVertexShader
    // The library's init clears the direct shader record (0x46 dwords) and marks it a program (flags 0x10), so a
    // selection after a fixed shader switches the hardware to program mode.
    std::memset(HostPtr(SYM(D3D_DirectVertexShader)), 0, 0x46 * 4);
    W32(SYM(D3D_DirectVertexShader) + 4, 0x10);
#endif
    InitializeVerticalBlank();
    Set(g_state.rt, SurfaceOf(g_buffers[1]));
    Set(g_state.zs, SurfaceOf(g_depth));
    UpdateViewportConstants();
    SetDev(XDK_CDevice_RenderWidth,w);SetDev(XDK_CDevice_RenderHeight,h);
    InitializeNativeProjectionMatrices(ctx);
    InitializeNativeSourceFences(ctx, pending.source_fences);
    ApplyDefaultStates(ctx);
    g_native_projection_ready=true;
    CommitNativeProjection(ctx,[&](auto&m){xdk::UpdateDeviceViewportRequest(NativeViewportLayout(),m,0,ctx.fcw);});
    if (a[5]) W32(a[5], kDevice);
    return 0;
}
#endif

// Native CPU submission/retirement; pixel readbacks and explicit GPU completion remain separate.

namespace {
// bytes a linear pixel container spans in guest memory, from its Size dword (pitch / 64 - 1 in bits 24..31, height - 1
// in 12..23, as PersistDisplay reads it); 0 for a swizzled one, whose Size is 0 and whose span is unknown here
uint32_t SurfaceBytes(uint32_t res) {
    uint32_t size = R32(res + 0x10);
    if (!size) return 0;
    return ((size >> 24 & 0xFF) + 1) * 64 * ((size >> 12 & 0xFFF) + 1);
}
}  // namespace

HLE_STDCALL(D3D_BlockOnResource, 1) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    uint32_t res = a[0];
    if (res && g_backend) {
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        Walk(Dev(kDevPush)); // Retire pending source readers before CPU access.
        uint32_t type = R32(res) & 0x70000;  // 0x40000 texture, 0x50000 surface
        if (type == 0x40000 || type == 0x50000) {
            uint32_t data = mem::VirtualFromPhysical(R32(res + 4));
            // perf diagnostic: who blocks on which surface, once each
            static std::unordered_set<uint32_t> seen;
            if (diag::Perf() && seen.insert(data).second) {
                uint32_t code[4] = {}, n = 0;
                for (uint32_t i = 0; i < 32 && n < 4; i++) {
                    uint32_t v = R32(ctx.esp + i * 4);
                    if (v >= X86CodeBase && v < X86CodeEnd) code[n++] = v;
                }
                LOGI("d3d: BlockOnResource on surface %08X, stack %08X %08X %08X %08X", data, code[0], code[1], code[2], code[3]);
            }
            g_backend->Sync(data, SurfaceBytes(res));
        } else {
            g_backend->WaitResource(res);
        }
    }
    gpu::MarkDirty(res);
    return 0;
}
// lock(resource, face, level, locked, rect, flags): D3DLOCK_NOOVERWRITE skips the block above, yet a
// title may read what the GPU drew

HLE_STDCALL(D3DResource_BlockUntilNotBusy, 1) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    if (a[0] && g_backend) {
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        Walk(Dev(kDevPush)); // Retire pending source readers before CPU access.
        g_backend->WaitResource(a[0]);
    }
    gpu::MarkDirty(a[0]);
    return 0;
}
#ifndef HAS_TEMP_DeviceBusyQuery
#define HAS_TEMP_DeviceBusyQuery 0
#endif
#if HAS_TEMP_DeviceBusyQuery
HLE_STDCALL(TEMP_DeviceBusyQuery, 0) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if(!g_backend||!g_backend->SupportsDeviceBusy())throw std::logic_error("Required native device status unavailable");
    Walk(Dev(kDevPush));
    const bool busy=g_backend->DeviceBusy();
    if(!busy)PublishNativeCompletedDeviceResults();
    return busy?1:0;
}
#endif
#if TEMP_SOURCE_DEVICE_5849 && HAS_D3DResource_IsBusy
X86_EXTERN_FUNC(GUEST_ORIG(D3DResource_IsBusy));
#endif
HLE_STDCALL(D3DResource_IsBusy, 1) {
#if TEMP_SOURCE_DEVICE_5849 && HAS_D3DResource_IsBusy
    // The original compares the resource's time with the last one the GPU reported. A title may call it in a loop
    // with no other device call, so it must consume the commands and look at the GPU itself.
    {
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        if (g_source_report) {
            Walk(Dev(kDevPush));
            PollNativeSourceFences();
        }
    }
    GUEST_ORIG(D3DResource_IsBusy)(ctx, kernel::g_base);
    ctx.esp -= (SOURCE_STACK_ARGS(D3DResource_IsBusy, 1) + 1) * 4;
    return ctx.eax;
#else
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    uint32_t res = a[0];
    if (!res) return 0;
    if (g_backend) Walk(Dev(kDevPush)); // Busy includes unconsumed inline draws.
    // set on the device, a surface also through its texture
    uint32_t common = R32(res), parent = (common & 0x70000) == 0x50000 ? R32(res + 0x14) : 0;
    if ((common & 0x780000) || (parent && (R32(parent) & 0x780000))) return 1;  // internal reference count
    return g_backend && g_backend->Busy(res) ? 1 : 0;
#endif
}
namespace d3d {
namespace {
xdk::VisibilityReports g_visibility_reports;
void PublishNativeVisibilityReport(uint32_t target,const gpu::VisibilityResult&value){
    mem::BackingLease lease;
    if(!lease.Contains(target,16)||R32(target+12)!=0xffffffffu)
        throw std::invalid_argument("Source visibility report backing/ownership changed");
    xdk::WriteSourceVisibilityReport(target,value,W32);
}
void PollNativeVisibilityReports(){
    ServiceOwnedNativeReturns();
    if(g_visibility_reports.Outstanding()){
        if(!g_backend)throw std::logic_error("Visibility publication without backend");
        g_visibility_reports.Poll(*g_backend,PublishNativeVisibilityReport);
    }
    ServiceOwnedNativeReturns();
}
void DrainNativeVisibilityReports(){
    if(g_backend)g_visibility_reports.Drain(*g_backend,PublishNativeVisibilityReport);
}
// Whole-device idle is a CPU visibility promise as well as a GPU fence.
// Only ended reports retire here;an active counter must survive an idle call.
void PublishNativeCompletedDeviceResults(){
    if(!g_backend)throw std::logic_error("Native device result publication without backend");
    if(!g_visibility_reports.Outstanding()&&!g_source_fences.Outstanding())return;
    TEMP_XBE_ZONE("Native device completed result publication");
    g_visibility_reports.DrainPending(*g_backend,PublishNativeVisibilityReport);
    if(g_source_fences.Outstanding()){
        if(!g_source_report)throw std::logic_error("Native completed source work lost its report owner");
        PollNativeSourceFences();
    }
    if(diag::Perf()){
        static const bool announced=[] {LOGR("native device idle result publication connected");return true;}();
        (void)announced;
    }
}
}
#include "xdk/owned_return_source.inc"
#include "xdk/source_fence_state.inc"
} // namespace d3d

#if TEMP_LATER_SOURCE_DEVICE
namespace { void ShowDrawnFrontBuffer(); }
#endif
HLE_STDCALL(D3D_BlockOnTime, 2) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    // Source stamps remain distinct from native GPU and CPU-publication IDs.
    if (diag::Perf()) {
        const uint32_t caller=R32(ctx.esp),kind=a[1];
        bool resource_helper=false;
#if HAS_TEMP_ResourceDataAcquireWait
        resource_helper=caller==SYM(TEMP_ResourceDataAcquireWait)+36 ||
                        caller==SYM(TEMP_ResourceDataAcquireWait)+51;
#endif
        temp_recomp::RecordSourceTimeWait(kind,resource_helper);
        if(resource_helper)LOG_FIRST(4,"d3d: source time wait resource-helper caller %08X stamp %08X kind %u",caller,a[0],kind);
        else LOG_FIRST(16,"d3d: source time wait UNMAPPED caller %08X stamp %08X kind %u",caller,a[0],kind);
    }
#if TEMP_SOURCE_DEVICE_5849
    if(g_source_device_retired)return 0; // The teardown completed all work first.
#endif
    WaitNativeSourceTime(ctx,a[0]);
#if TEMP_LATER_SOURCE_DEVICE
    ShowDrawnFrontBuffer();
#endif
    return 0;
}
HLE_STDCALL(D3DDevice_BlockOnFence, 1) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    WaitNativeSourceTime(ctx,a[0]);
    return 0;
}
HLE_STDCALL(D3DDevice_InsertFence, 0) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
#if HAS_D3D_SetFence
    return GUEST_CALL(D3D_SetFence,ctx,{0});
#else
    throw std::logic_error("Original source fence producer unavailable");
#endif
}
HLE_STDCALL(D3DDevice_IsFencePending, 1) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    Walk(Dev(kDevPush));
    // The walker already polled. Preserve the observation after a capture sink.
    if (temp_recomp::queue_capture_sink.load(std::memory_order_relaxed)) PollNativeSourceFences();
    return xdk::SourceFenceTimeline::Pending(a[0],Dev(XDK_CDevice_Time),g_source_fences.Passed())?1:0;
}
#if HAS_D3D_SetFence
X86_EXTERN_FUNC(GUEST_ORIG(D3D_SetFence));
#endif
HLE_STDCALL(D3D_SetFence, 1) {
#if TEMP_RECOMP_OBSERVED_FENCE_3925
    using Scope=temp_recomp::IndexedSourceCallScope;
    if(Scope::HasPendingOutput()&&temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::Held(g_lock))
        Scope::MaterializeBeforeOpaqueCall();
#endif
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
#if HAS_D3D_SetFence
#if TEMP_SOURCE_DEVICE_5849
    if(Dev(XDK_CDevice_Flags)&4)throw std::logic_error("A fence inside a recorded push buffer is unsupported");
#endif
    if(!g_source_report)throw std::logic_error("Source fence producer before initialization");
    const auto entry_stack=ctx.esp;
    // Original CPU writer preserves flags,deferred kickoff,rings and return.
    GUEST_ORIG(D3D_SetFence)(ctx,kernel::g_base);
    const auto result=ctx.eax;ctx.esp=entry_stack; // HLE wrapper returns once.
#if TEMP_RECOMP_OBSERVED_FENCE_3925
    if(Scope::HasPendingOutput()){
        // Generated code covers the original writer. The host poll can also
        // publish earlier asynchronous results at guest-selected addresses.
        if(g_source_fences.Outstanding() || g_visibility_reports.Outstanding() ||
           (g_native_return_links && g_native_return_links->Pending()) || OwnedNativeReturnPending())
            Scope::MaterializeBeforeOpaqueCall();
        else {
            const auto layout=xdk::SourceFenceLayout(XDK_VertexShader_RecordVersion,XDK_CDevice_Size,
                                                     XDK_CDevice_Time,kDevPush,kDevThreshold,XDK_CDevice_FenceReport);
            Scope::MaterializeForAccess(kDevice+layout.report,4);
            Scope::MaterializeForAccess(g_source_report,4);
        }
    }
#endif
    PollNativeSourceFences();return result;
#else
    throw std::logic_error("Original source fence producer unavailable");
#endif
}
#if TEMP_RECOMP_OBSERVED_FENCE_3925
#define TEMP_RECOMP_FENCE_SYMBOL_(name) #name
#define TEMP_RECOMP_FENCE_SYMBOL(name) TEMP_RECOMP_FENCE_SYMBOL_(name)
extern "C" void temp_recomp_observed_fence_3925(X86Context&,uint8_t*)
    __attribute__((alias(TEMP_RECOMP_FENCE_SYMBOL(GUEST(D3D_SetFence)))));
#undef TEMP_RECOMP_FENCE_SYMBOL
#undef TEMP_RECOMP_FENCE_SYMBOL_
#endif
HLE_STDCALL(D3D_KickOffAndWaitForIdle, 0) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if (g_backend) Walk(Dev(kDevPush)); // Preserve native fence/submission order.
    if (diag::Perf()) LOG_FIRST(16, "native GPU flush caller: explicit-idle return %08X", R32(ctx.esp));
    if (g_backend) CompleteNativeGpuWork("explicit idle");
    return 0;
}
namespace d3d {
gpu::DeviceProgress ReadNativeDeviceProgress(uint32_t device) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if(device!=kDevice||!g_backend||!g_backend->SupportsDeviceBusy())
        throw std::logic_error("Required native device progress unavailable");
    Walk(Dev(kDevPush));
    const auto progress=g_backend->ReadDeviceProgress();
    // The scanner emits this closed get/put/busy idiom. A busy snapshot keeps
    // its nonblocking polling contract;an idle reply must expose prior writes.
    if(!progress.busy&&progress.completed==progress.submitted)PublishNativeCompletedDeviceResults();
    return progress;
}
uint32_t NativeCacheRequestStatus(uint32_t register_base) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if(register_base!=0xfd000000u||!g_backend||!g_backend->SupportsDeviceBusy())
        throw std::logic_error("Unsupported native cache request status");
    if(g_native_cache_failure)std::rethrow_exception(g_native_cache_failure);
    // Requests are synchronous. A read serialized after a request can only
    // acknowledge it once CompleteNativeCacheRequest has waited for real work.
    return 0;
}
void CompleteNativeCacheRequest(uint32_t register_base,uint32_t request) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if(register_base!=0xfd000000u||request!=0x10000u||!g_backend||!g_backend->SupportsDeviceBusy())
        throw std::logic_error("Unsupported native cache request");
    if(g_native_cache_failure)std::rethrow_exception(g_native_cache_failure);
    try { Walk(Dev(kDevPush));CompleteNativeGpuWork("native cache request"); }
    catch (...) {g_native_cache_failure=std::current_exception();throw;}
    std::atomic_thread_fence(std::memory_order_seq_cst);
}
// The display driver's HDTV pixel clock written inline, as D3D8LTCG titles do (TEMP_D3DHdtvClock is the same code
// as a function). The host swap chain owns the output timing, so no clock is set, but the word must be one the
// driver writes. The latch is kept as a word: the driver flips bit 0 of what it reads back.
namespace { std::atomic<uint32_t> g_hdtv_clock_latch{0}; }
void NativeHdtvClock(uint32_t register_base,uint32_t word) {
    if(register_base!=0xfd000000u||(word!=0xdaebcu&&word!=0xe2194u&&word!=0x108e48u))
        throw std::invalid_argument("Unknown native HDTV clock write");
}
uint32_t NativeHdtvClockLatch(uint32_t register_base) {
    if(register_base!=0xfd000000u)throw std::invalid_argument("Unknown native HDTV clock latch");
    return g_hdtv_clock_latch.load(std::memory_order_relaxed);
}
void SetNativeHdtvClockLatch(uint32_t register_base,uint32_t latch) {
    if(register_base!=0xfd000000u||latch>1)throw std::invalid_argument("Unknown native HDTV clock latch");
    g_hdtv_clock_latch.store(latch,std::memory_order_relaxed);
}
} // namespace d3d

#if TEMP_RECOMP_OBSERVED_FENCE_3925
namespace d3d { namespace {
static thread_local bool g_indexed_kick3925=false;
static void GuardIndexedKickoff3925();
} }
#endif
HLE_FASTCALL(CDevice_KickOff, 0) {
#if TEMP_RECOMP_OBSERVED_FENCE_3925
    using Scope=temp_recomp::IndexedSourceCallScope;
    if(Scope::HasPendingOutput()&&temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::Held(g_lock))
        Scope::MaterializeBeforeOpaqueCall();
#endif
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if (g_backend) {
#if TEMP_RECOMP_OBSERVED_FENCE_3925
        struct IndexedKick {
            bool previous=std::exchange(g_indexed_kick3925,true);
            ~IndexedKick(){g_indexed_kick3925=previous;}
        } indexed_kick;
        if(ctx.ecx!=kDevice)Scope::MaterializeBeforeOpaqueCall();
        GuardIndexedKickoff3925();
#endif
        Walk(Dev(kDevPush));
#if TEMP_RECOMP_OBSERVED_FENCE_3925
        // Earlier backend work may still be opaque, including an empty walk.
        Scope::MaterializeBeforeOpaqueCall();
#endif
        g_backend->Kick();
    }
    return 0;
}
#if TEMP_RECOMP_OBSERVED_FENCE_3925
#define TEMP_RECOMP_KICK_SYMBOL_(name) #name
#define TEMP_RECOMP_KICK_SYMBOL(name) TEMP_RECOMP_KICK_SYMBOL_(name)
extern "C" void temp_recomp_observed_kick_3925(X86Context&,uint8_t*)
    __attribute__((alias(TEMP_RECOMP_KICK_SYMBOL(GUEST(CDevice_KickOff)))));
#undef TEMP_RECOMP_KICK_SYMBOL
#undef TEMP_RECOMP_KICK_SYMBOL_
#endif

#ifndef HAS_TEMP_D3DMakeSpace
#define HAS_TEMP_D3DMakeSpace 0
#endif
#if HAS_TEMP_D3DMakeSpace
// Earlier CDevice::MakeSpace has one this pointer in ECX. Recognition supplies
// that reviewed argument map; a different device is not a supported submission.
HLE_STDCALL(TEMP_D3DMakeSpace, 1) {
    if(a[0]!=kDevice)throw std::invalid_argument("Unknown source device in MakeSpace");
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    return ScratchPush();
}
#endif

HLE_STDCALL(D3DDevice_MakeSpace, 0) {
    LOG_FIRST(16, "d3d: MakeSpace from %08X, some caller still pushes hardware commands", R32(ctx.esp));
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    return ScratchPush();
}
#if TEMP_SOURCE_DEVICE_5849 && HAS_D3D_MakeRequestedSpace
X86_EXTERN_FUNC(GUEST_ORIG(D3D_MakeRequestedSpace));
#endif
HLE_STDCALL(D3D_MakeRequestedSpace, 2) {
    LOG_FIRST(16, "d3d: MakeRequestedSpace from %08X", R32(ctx.esp));
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
#if TEMP_LATER_SOURCE_DEVICE
    if (Dev(XDK_CDevice_Flags) & 4) {
#if TEMP_SOURCE_DEVICE_5849 && HAS_D3D_MakeRequestedSpace
        // The title records its own push buffer: the original counts the overflow and starts over in it.
        const auto stack = ctx.esp;
        GUEST_ORIG(D3D_MakeRequestedSpace)(ctx, kernel::g_base);
        const auto result = ctx.eax;
        ctx.esp = stack;  // the HLE return pops once
        return result;
#endif
        throw std::logic_error("Recording a push buffer is unsupported");
    }
    return ScratchPush(std::max(a[0], a[1]));  // the bytes the caller needs and would like
#endif
    return ScratchPush();
}

HLE_STDCALL(D3DDevice_BlockUntilVerticalBlank, 0) {
    if(!NativeVBlankEvents()){
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
        return 0;
    }
    if(!kVBlank||!kDevice)throw std::runtime_error("Vertical blank device/event layout is unavailable");
    // Original XDK behavior: clear the device event, then wait nonalertably for
    // its next real interrupt. The existing blank worker still publishes the
    // count,event and original callback; no synthetic completion or title hook.
    const auto status=WaitForNextEvent(FromPointer(kDevice+XDK_CDevice_VBlankEvent));
    if(status==0)gpu::refresh_completion_wait_hint.Arm();
    return status;
}
HLE_STDCALL(D3DDevice_SetFlickerFilter, 1) { return 0; }
HLE_STDCALL(D3DDevice_SetSoftDisplayFilter, 1) { return 0; }
HLE_STDCALL(D3DDevice_EnableOverlay, 1) { return 0; }
// the front buffer, read back at the guest size, is kept for the next instance after a quick reboot, which may
// fade from it at its first frames
HLE_STDCALL(D3DDevice_PersistDisplay, 0) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
#if TEMP_LATER_SOURCE_DEVICE
    const uint32_t front = Dev(kDevFrontBuffer);
#else
    const uint32_t front = g_buffers[0];
#endif
    uint32_t size = R32(front + 0x10);
    uint32_t pitch = ((size >> 24 & 0xFF) + 1) * 64, height = (size >> 12 & 0xFFF) + 1, bytes = pitch * height;
    uint32_t data = mem::VirtualFromPhysical(R32(front + 4));
    if (g_backend) g_backend->Sync(data, bytes);
#if TEMP_LATER_SOURCE_DEVICE
    // Like the library: the surface kept before goes back, the copy (header, pixels at +0x40, the layout a quick
    // reboot restores) is the title's at AvGetSavedDataAddress. DOAX copies it into its new back buffer after a Reset.
    // The library's own Swap frees it at the first frame after a mode change.
    if (const uint32_t old = kernel::SavedDataAddress()) {
        mem::FreeContiguous(old);
        kernel::SetSavedDataAddress(0);
    }
    const uint32_t block = mem::AllocContiguous(0x40 + bytes, 0, 0xFFFFFFFF, 0x1000);
    if (!block) return 0x80004005u;
    W32(block, (R32(front) & 0xFFFF0000u) | 1);
    W32(block + 4, mem::PhysicalFromVirtual(block + 0x40));
    W32(block + 8, 0);
    W32(block + 0xC, R32(front + 0xC));
    W32(block + 0x10, size);
    {
        auto* pixels = static_cast<char*>(HostPtr(block + 0x40));
        auto write = temp_recomp::AdmitHostWrite(pixels, bytes);
        std::memcpy(pixels, HostPtr(data), bytes);
    }
    kernel::SetSavedDataAddress(block);
#endif
    kernel::SavePersistedDisplay(R32(front), R32(front + 0xC), size, HostPtr(data), bytes);
    LOGI("d3d: PersistDisplay, %u bytes", bytes);
    return 0;
}
HLE_STDCALL(D3DDevice_FlushVertexCache, 0) { return 0; }

HLE_STDCALL(D3DDevice_SetGammaRamp, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    XDK_REQUIRE("native gamma CPU state",XDK_KEY(Gamma_RecordVersion),XDK_KEY(CDevice_Size),XDK_KEY(CDevice_GammaRamps),XDK_KEY(CDevice_GammaPending),XDK_KEY(CDevice_GammaCurrent),XDK_KEY(CDevice_SwapCount),XDK_DATA(D3D_Device),XDK_DATA(D3D_pDevice));
    const xdk::GammaLayout5849 layout{XDK_Gamma_RecordVersion,XDK_CDevice_Size,XDK_CDevice_GammaRamps,XDK_CDevice_GammaPending,XDK_CDevice_GammaCurrent,XDK_CDevice_SwapCount};
    xdk::RequireGammaLayout5849(layout);
    if(ctx.df)throw std::invalid_argument("Native gamma requires forward-copy ABI");
    std::array<uint8_t,xdk::kGammaRampBytes>ramp;bool upload=false;
    {
        mem::BackingLease lease;
        if(!lease.Contains(kDevicePtr,4)||!lease.Contains(kDevice,layout.device_bytes)||!lease.Contains(a[1],xdk::kGammaRampBytes))throw std::invalid_argument("Invalid native gamma backing");
        if(R32(kDevicePtr)!=kDevice)throw std::invalid_argument("Native gamma device identity changed");
        const auto result=xdk::StoreGamma5849({static_cast<uint8_t*>(HostPtr(kDevice)),layout.device_bytes},layout,{static_cast<const uint8_t*>(HostPtr(a[1])),xdk::kGammaRampBytes},a[0]);
        upload=result.changed&&result.immediate;
        if(upload)std::memcpy(ramp.data(),HostPtr(kDevice+layout.ramps+result.slot*xdk::kGammaRampBytes),ramp.size());
    }
    if(upload&&g_backend)g_backend->SetGamma(ramp.data());
    return 0;
}


#if HAS_TEMP_GammaRampPublish
HLE_STDCALL(TEMP_GammaRampPublish, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
#if XDK_VertexShader_RecordVersion == 4134
    XDK_REQUIRE("native gamma driver",XDK_KEY(CDevice_TileController));
    if(a[0]!=kDevice+XDK_CDevice_TileController)  // the display driver's record, which also owns the tiles
#else
    XDK_REQUIRE("native gamma driver",XDK_KEY(Gamma_RecordVersion),XDK_KEY(CDevice_Size),
        XDK_KEY(CDevice_GammaRamps),XDK_KEY(CDevice_GammaPending),XDK_KEY(CDevice_GammaCurrent),XDK_KEY(CDevice_SwapCount));
    xdk::RequireGammaLayout5849({XDK_Gamma_RecordVersion,XDK_CDevice_Size,XDK_CDevice_GammaRamps,
        XDK_CDevice_GammaPending,XDK_CDevice_GammaCurrent,XDK_CDevice_SwapCount});
    // The source miniport's ramps begin at +0x1dc. CPU slot/current/pending
    // mirrors were already published by the caller and stay untouched here.
    if(a[0]!=kDevice+XDK_CDevice_GammaRamps-0x1dc)
#endif
        throw std::invalid_argument("Unknown native gamma driver context");
    if(!g_backend)throw std::logic_error("Native gamma display backend unavailable");
    std::array<uint8_t,xdk::kGammaRampBytes>ramp;
    {
        mem::BackingLease lease;
        if(!lease.Contains(a[0],4)||!lease.Contains(a[1],ramp.size()))
            throw std::invalid_argument("Unmapped native gamma driver input");
        std::memcpy(ramp.data(),HostPtr(a[1]),ramp.size());
    }
    // This driver entry never submits the source command buffer. Preserve
    // pending source work while the native queue owns these display bytes.
    g_backend->SetGamma(ramp.data());
    return 0;
}
#endif

#if HAS_TEMP_D3DHdtvClock
// The display driver's pixel clock for a 480p, 720p or 1080i mode: when a swap applies such a mode, it
// writes the clock word to the GPU's RAMDAC (register base + 0x680680) and flips bit 0 of +0x6806A0.
// The host swap chain owns the PC's output timing, so there is no clock to set.
HLE_STDCALL(TEMP_D3DHdtvClock, 1) {
    XDK_REQUIRE("native HDTV clock",XDK_KEY(CDevice_TileController));
    if(a[0]!=kDevice+XDK_CDevice_TileController)  // the display driver's record
        throw std::invalid_argument("Unknown native HDTV clock context");
    return 0;
}
#endif

// targets and presentation

namespace { void RefreshNativeFvfSystem(uint16_t precision); }

#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetRenderTarget
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetRenderTarget));
#endif
namespace {
struct DirectTargetHost {
    X86Context& ctx;
    static uint32_t DeviceWord(uint32_t offset) { return Dev(offset); }
    static void SetDeviceWord(uint32_t offset, uint32_t value) { SetDev(offset, value); }
    static gpu::Surface Surface(uint32_t resource) { return SurfaceOf(resource); }
    static void RestoreBacking([[maybe_unused]] uint32_t resource, [[maybe_unused]] bool depth) {
#if TEMP_NATIVE_DEVICE_RELEASE_5849
        RestoreNativeHeldFramebuffer(resource, depth);
#endif
    }
    void RetainReference(uint32_t resource) { d3d::AddRef(ctx, resource); }
    void ReleaseReference(uint32_t resource) { d3d::Release(ctx, resource); }
    static uint32_t RequestedRenderState(uint32_t index) { return R32(kRenderState + index * 4); }
    static uint32_t ReadWord(uint32_t address) { return R32(address); }
    void RefreshFixedProgram() { RefreshNativeFvfSystem(ctx.fcw); }
    static void SurfaceSize(const gpu::Surface& source, uint32_t& width, uint32_t& height) {
        gpu::SurfaceSize(source, width, height);
    }
    void PublishViewport(const std::array<uint32_t, 6>& viewport) {
        CommitNativeProjection(ctx, [&](auto& memory) {
            memory.ValidateViewportSurface();
            xdk::UpdateDeviceViewportValues(NativeViewportLayout(), memory, viewport, ctx.fcw);
        });
    }
    static void ReclaimReleasedBackings() {
#if TEMP_NATIVE_DEVICE_RELEASE_5849
        ReclaimReleasedTitleBackings();
#endif
    }
};
} // namespace

HLE_STDCALL(D3DDevice_SetRenderTarget, 2) {
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetRenderTarget
    const auto result=InvokeDeviceCpu3925(ctx,[](X86Context&c,uint8_t*b){TargetCall3925 scope;GUEST_ORIG(D3DDevice_SetRenderTarget)(c,b);},SOURCE_STACK_ARGS(D3DDevice_SetRenderTarget,2),
        [&]{CaptureTargets3925();CaptureDeviceCpu3925();UpdateViewportConstants();});
#if TEMP_LATER_SOURCE_DEVICE
    // Its surface format follows the binding as a separate packet, which the walk above consumed for the sample scale.
    // The record still describes the complete layout.
    g_raw_color_layout_changed=false;
#endif
    return result;
#endif
    XDK_REQUIRE("native depth pitch",XDK_KEY(CDevice_Size),XDK_KEY(CDevice_DepthPitch));
    xdk::RequireDepthPitchLayout(XDK_CDevice_Size,XDK_CDevice_DepthPitch);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNoNativePushRecording("SetRenderTarget");
    Walk(Dev(kDevPush)); // Pending inline values/draws precede this direct state change.
    constexpr xdk::TargetDeviceFields fields{kDevRenderTarget, kDevDepth, kDevZScale, XDK_CDevice_DepthPitch,
        XDK_CDevice_RenderWidth, XDK_CDevice_RenderHeight,
        XDK_CDevice_VertexShader != xdk::kUnknown ? std::optional<uint32_t>{XDK_CDevice_VertexShader} : std::nullopt};
    DirectTargetHost host{ctx};
    xdk::SetDirectRenderTargets(g_state_data, g_inline_raster, g_raw_color_layout_changed, fields, a[0], a[1], host);
    return 0;
}

#if HAS_D3DDevice_SetRenderTargetFast
#if !TEMP_LATER_SOURCE_DEVICE
#error "D3DDevice_SetRenderTargetFast is only reviewed for libraries that keep their own device record"
#endif
// The same binding without the layout commands: the new surfaces must have the layout of the old ones.
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetRenderTargetFast));
HLE_STDCALL(D3DDevice_SetRenderTargetFast, 3) {
    const auto result=InvokeDeviceCpu3925(ctx,[](X86Context&c,uint8_t*b){TargetCall3925 scope;GUEST_ORIG(D3DDevice_SetRenderTargetFast)(c,b);},
        SOURCE_STACK_ARGS(D3DDevice_SetRenderTargetFast,3),[&]{CaptureTargets3925();CaptureDeviceCpu3925();UpdateViewportConstants();});
    g_raw_color_layout_changed=false;
    return result;
}
#endif

#if HAS_D3DDevice_Reset && !TEMP_SOURCE_DEVICE
// The plain 5849 device's frame buffers are the runtime's. The library waits for the GPU, frees its frame buffers,
// makes new ones for the new parameters, sets the display mode, binds the new back buffer and depth buffer and clears
// both. A Reset to the same size, formats and buffer count keeps the runtime's buffers, so references the title
// still holds stay valid; they are bound and cleared as the new ones would be. The native device does not use the
// multisample type, the one thing Call of Duty 3's Reset changes. Another layout stops with an error.
#if !HAS_D3DDevice_SetRenderTarget || !HAS_D3DDevice_Clear
#error "The library's D3DDevice_Reset calls SetRenderTarget and Clear; both must be recognized"
#endif
HLE_STDCALL(D3DDevice_Reset, 1) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    const uint32_t pp = a[0];  // D3DPRESENT_PARAMETERS
    const uint32_t w = R32(pp) ? R32(pp) : 640, h = R32(pp + 4) ? R32(pp + 4) : 480;
    const uint32_t color_fmt = gpu::LinearColorFormat(R32(pp + 8));
    const uint32_t buffer_count = 1 + std::min(std::max<uint32_t>(R32(pp + 12), 1), 2u);
    const uint32_t depth_fmt = R32(pp + 0x20) ? gpu::LinearDepthFormat(R32(pp + 0x24)) : 0;
    const uint32_t held_depth_fmt = g_depth ? SurfaceOf(g_depth).format >> 8 & 0xFF : 0;
    LOGI("d3d: Reset %ux%u format %X buffers %u depth %X multisample %X flags %X interval %X", w, h, color_fmt,
         buffer_count, depth_fmt, R32(pp + 0x10), R32(pp + 0x28), R32(pp + 0x30));
    if (w != g_frame_w || h != g_frame_h || color_fmt != g_scanout_format || buffer_count != g_buffer_count ||
        depth_fmt != held_depth_fmt) {
        LOGE("d3d: Reset from %ux%u format %X buffers %u depth %X needs new frame buffers", g_frame_w, g_frame_h,
             g_scanout_format, g_buffer_count, held_depth_fmt);
        throw std::runtime_error("D3DDevice_Reset to another frame buffer layout is unsupported");
    }
    if (g_backend) {
        Walk(Dev(kDevPush));
        CompleteNativeGpuWork("device reset");
    }
#if XDK_VBlank_RecordVersion != 3925
    SetRefreshRate(pp);
#endif
    GUEST_CALL(D3DDevice_SetRenderTarget, ctx, {Dev(kDevBackBuffer), g_depth});
    GUEST_CALL(D3DDevice_Clear, ctx, {0, 0, 3, 0, 0x3F800000, 0});  // target and depth, black, 1.0
    return 0;
}
#elif HAS_D3DDevice_Reset
#if !TEMP_LATER_SOURCE_DEVICE
#error "D3DDevice_Reset is only reviewed for libraries that keep their own device record and for the plain 5849 device"
#endif
// The library waits for the GPU, frees its frame buffers, makes new ones for the new parameters and binds them with
// SetRenderTarget. Then the runtime takes the new buffers and frame the way CreateDevice does.
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_Reset));
HLE_STDCALL(D3DDevice_Reset, 1) {
    const uint32_t parameters = a[0];
    const auto result=InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_Reset),SOURCE_STACK_ARGS(D3DDevice_Reset,1),
        [&]{CaptureTargets3925();CaptureDeviceCpu3925();UpdateViewportConstants();});
    if (int32_t(result) < 0) return result;
    std::array<uint32_t, 2> size;
    {
        mem::BackingLease lease;
        if (!lease.Contains(parameters, sizeof(size))) throw std::invalid_argument("Unmapped Reset parameters");
        std::memcpy(size.data(), HostPtr(parameters), sizeof(size));
    }
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    const auto front = AdoptSourceFramebuffers(size[0] ? size[0] : 640, size[1] ? size[1] : 480);
    LOGI("d3d: Reset %ux%u, buffers %u, front %ux%u", g_frame_w, g_frame_h, g_buffer_count,
         front.size ? (front.size & 0xfff) + 1 : 0, front.size ? ((front.size >> 12) & 0xfff) + 1 : 0);
    return result;
}
#endif

HLE_STDCALL(D3DDevice_GetBackBuffer2, 1) {
    int32_t i = int32_t(a[0]);
    uint32_t s = i < 0 ? g_buffers[0] : g_buffers[std::min<uint32_t>(uint32_t(i) + 1, g_buffer_count - 1)];
    W32(s, R32(s) + 1);
    return s;
}

HLE_STDCALL(D3DDevice_GetRenderTarget2, 0) {
    uint32_t s = Dev(kDevRenderTarget);
    if (s) W32(s, R32(s) + 1);
    return s;
}

HLE_STDCALL(D3DDevice_GetDepthStencilSurface2, 0) {
    uint32_t s = Dev(kDevDepth);
    if (s) W32(s, R32(s) + 1);
    return s;
}

namespace {
std::atomic<uint32_t> g_presents{0};
}  // namespace

namespace d3d {void PollNativeStackSourceComparison();void ConfigureUniformCallCapture();void PollUniformCallCapture(uint32_t);void PollDynamicRows();}

namespace d3d {
struct FramebufferDeliveryHost {
    static auto AcquireBacking() { return mem::BackingLease{}; }
    static uint32_t VirtualAddress(uint32_t at) { return mem::VirtualFromPhysical(at); }
    static gpu::Surface CaptureColor(const gpu::TextureDesc& description) {
        return xdk::NativeSurfaceSource::CaptureInlineColor(description);
    }
    static auto LockGraphics() { return std::lock_guard<temp_recomp::GuestRecursiveMutex>(g_lock); }
    static gpu::Backend* Backend() { return g_backend ? &*g_backend : nullptr; }
    static auto ReadCompletionMode() { return g_framebuffer_mode.Read(); }
    static xdk::FramebufferMode::Snapshot ReadMode() { return {g_frame_w, g_frame_h, g_scanout_format}; }

    static bool HandingOver() { return app::HandingOver(); }
    static bool NativePacingEnabled() { return NativeDisplayPacing(); }
    static unsigned PresentCount() { return g_presents.load(); }
    static void SplashFirstFrame() { app::SplashFirstFrame(); }
    static void FinishHandover() { CompleteNativeGpuWork("native handover"); app::FinishHandover(); }
    static void FinishCompletedHandover() { app::FinishHandover(); }
    static void Pace() { app::Pace(); }
    static void MarkPresented() { ++g_presents; kernel::SetSavedDataAddress(0); }
    static void TracePresented(uint32_t physical, const gpu::Surface& front) {
        static const bool trace=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_COMMANDS");return v&&std::strcmp(v,"1")==0;}();
        static unsigned traces=0;
        if(trace&&traces++<8)std::fprintf(stderr,"native display complete: physical %08X identity %08X %ux%u present %u\n",
            physical,front.native.identity,front.native.width,front.native.height,g_presents.load());
    }
};

void PresentFramebufferOffset(uint32_t physical) {
    FramebufferDeliveryHost host;
    xdk::DeliverFramebufferOffset(physical, {mem::kPhysicalSize, mem::kKernelDataSize}, host);
}

} // namespace d3d

// the ramp SetGammaRamp, inlined or original, left for the vertical blank that shows this swap
static void ApplyPendingGamma() {
    if (!g_backend || XDK_CDevice_GammaPending == xdk::kUnknown || XDK_CDevice_GammaRamps == xdk::kUnknown) return;
    // the slot an inlined SetGammaRamp writes does not always match this swap's parity, so take
    // whichever slot is pending, the one for this swap last
    uint32_t cur = Dev(kDevSwapCount) & 1;
    for (uint32_t k = 0; k < 2; k++) {
        uint32_t i = (cur + 1 + k) & 1;
        if (Dev(XDK_CDevice_GammaPending + i * 4) == 1) {
            SetDev(XDK_CDevice_GammaPending + i * 4, 0);
            g_backend->SetGamma(static_cast<const uint8_t*>(HostPtr(kDevice + XDK_CDevice_GammaRamps + i * 0x300)));
        }
    }
}

#if TEMP_LATER_SOURCE_DEVICE
#include "xdk/swap_4134.inc"
#endif
HLE_STDCALL(D3DDevice_Swap, 1) {
    app::SplashFirstFrame();
    // handed over from the previous instance: the window opens on the second frame, the first picture with
    // anything drawn over it right after
    if (app::HandingOver() && g_presents >= 2) {
        {
            std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
            Walk(Dev(kDevPush)); // Drain the last pending picture before handover.
            if (diag::Perf()) LOG_FIRST(4, "native GPU flush caller: handover return %08X", R32(ctx.esp));
            if (g_backend) CompleteNativeGpuWork("swap handover");
        }
        app::FinishHandover();
    }
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNoNativePushRecording("Swap");
    Walk(Dev(kDevPush)); // Publish pending draws before gamma, presentation and buffer rotation.
    if(const auto changed=temp_recomp::RuntimeInlineConstantControl().Poll())
        LOGR("native constant comparison policy: %s",temp_recomp::InlineConstantPolicyName(*changed));
    if(auto*control=temp_recomp::UniformRecordComparisonControl())
        if(const auto changed=control->Poll())
            LOGR("native uniform record comparison policy: %s",temp_recomp::InlineConstantPolicyName(*changed));
    if(auto*control=temp_recomp::StackUniformComparisonControl())
        if(const auto changed=control->Poll())
            LOGR("native stack uniform comparison policy: %s",temp_recomp::InlineConstantPolicyName(*changed));
    d3d::PollNativeStackSourceComparison();
    d3d::PollUniformCallCapture(g_presents.load(std::memory_order_relaxed));
    d3d::PollNativePreparationComparison();
    d3d::PollNativePrimitiveCaptureComparison();
    d3d::PollDynamicRows();
#if TEMP_LATER_SOURCE_DEVICE
    return SwapSourceDevice(ctx, a[0]);
#else
    g_presents++;
    // the kept display is shown until the title presents its own
    kernel::SetSavedDataAddress(0);
    ApplyPendingGamma();
    // The native backend paces the actual display after queued draw preparation.
    // Keep the headless/null-backend cadence without waiting twice when rendering.
    if (g_backend) {
#if TEMP_NATIVE_DEVICE_RELEASE_5849
        RestoreMaterializedColor(g_buffers[1]);
#endif
        if(!NativeDisplayPacing())app::Pace(); // developer reference comparison
        g_backend->Present(SurfaceOf(g_buffers[1]));
    } else app::Pace();
    // like the XDK, the surfaces stay put and their memory rotates: titles keep back buffer pointers and copy its data
    uint32_t last = g_buffers[g_buffer_count - 1], data = R32(last + 4), lk = R32(last + 8);
    for (uint32_t i = g_buffer_count - 1; i > 0; i--) {
        W32(g_buffers[i] + 4, R32(g_buffers[i - 1] + 4));
        W32(g_buffers[i] + 8, R32(g_buffers[i - 1] + 8));
    }
    W32(g_buffers[0] + 4, data);
    W32(g_buffers[0] + 8, lk);
#if TEMP_NATIVE_DEVICE_RELEASE_5849
    RestoreMaterializedColor(Dev(kDevRenderTarget));
#endif
    Set(g_state.rt, SurfaceOf(Dev(kDevRenderTarget)));
    uint32_t n = Dev(kDevSwapCount) + 1;
    SetDev(kDevSwapCount, n);
    return n;
#endif
}

HLE_STDCALL(D3DDevice_Clear, 6) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
#if TEMP_SOURCE_DEVICE_5849
    RequireNoPushRecording("Clear");
#endif
    RequireNoNativePushRecording("Clear");
    Walk(Dev(kDevPush)); // Earlier inline draws must precede this native operation.
    // Direct API clears do not publish the original packed register values.
    // Require fresh raw parameters instead of accidentally reusing stale ones.
    g_inline_clear.Reset();
    const uint8_t* rects = a[0] && a[1] ? static_cast<const uint8_t*>(HostPtr(a[1])) : nullptr;
    auto z = ArgF(a, 4);
    if (a[2] & 1) {
        const auto format = (g_state.zs.format >> 8) & 255;
        if (temp_recomp::IsFloat16Depth(format))
            z = temp_recomp::DecodeF16DepthCode(temp_recomp::SourceF16ClearCode(x87_load32(a[4])));
        if (temp_recomp::IsF24Depth(format))
            z = temp_recomp::StoreF24DepthCode(temp_recomp::SourceF24ClearCode(x87_load32(a[4])));
    }
    const auto samples = xdk::SampleClearRects(g_state, a[0], rects);
    if (g_backend && samples.empty()) g_backend->Clear(g_state, a[0], rects, a[2], a[3], z, a[5]);
    else if (g_backend) g_backend->Clear(g_state, uint32_t(samples.size()),
        reinterpret_cast<const uint8_t*>(samples.data()), a[2], a[3], z, a[5]);
    return 0;
}

HLE_STDCALL(D3DDevice_CopyRects, 5) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
#if TEMP_SOURCE_DEVICE_5849
    RequireNoPushRecording("CopyRects");
#endif
    RequireNoNativePushRecording("CopyRects");
    Walk(Dev(kDevPush)); // Earlier inline draws must precede this native operation.
    if (g_backend) g_backend->Copy(SurfaceOf(a[0]), SurfaceOf(a[3]), a[2], a[1], a[4]);
    return 0;
}

#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetViewport
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetViewport));
#endif
HLE_STDCALL(D3DDevice_SetViewport, 1) {
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetViewport
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SetViewport),SOURCE_STACK_ARGS(D3DDevice_SetViewport,1),[&]{CaptureDeviceCpu3925();UpdateViewportConstants();});
#endif
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    CommitNativeProjection(ctx,[&](auto&m){m.ValidateViewportRequest(a[0]);xdk::UpdateDeviceViewportRequest(NativeViewportLayout(),m,a[0],ctx.fcw);});
    return 0;
}

HLE_STDCALL(D3DDevice_SetScissors, 3) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    CommitNativeProjection(ctx,[&](auto&m){m.ValidateScissorRequest(a[0],a[2]);xdk::UpdateDeviceScissors(NativeScissorLayout(),m,a[0],a[1],a[2],ctx.fcw);});
    return 0;
}


HLE_STDCALL(D3DDevice_SetScreenSpaceOffset, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    Walk(Dev(kDevPush));
    XDK_REQUIRE("native screen-space offset",XDK_DATA(D3D_ScreenSpaceOffsetBias),XDK_KEY(CDevice_ScreenSpaceOffset));
    const xdk::ScreenOffsetLayout layout{kDevice,XDK_CDevice_Size,XDK_CDevice_ScreenSpaceOffset,SYM(D3D_ScreenSpaceOffsetBias)};
    CommitNativeProjection(ctx,[&](auto&m){m.Require(layout.bias,4);xdk::UpdateDeviceScreenOffset(layout,m,a[0],a[1],ctx.fcw);});
    // Fixed-program publication must finish outside the backing lease and
    // precede the viewport CPU cache/vector calculation,as in the library.
    CommitNativeProjection(ctx,[&](auto&m){m.PublishViewport();});
    return 0;
}

// render states

HLE_FASTCALL(D3DDevice_SetRenderState_Simple, 0) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    // Consume earlier draws before changing native state or source readback.
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    uint32_t method = a[0] & 0x1FFC, value = a[1];
    SetSimple(method, value);
    return 0;
}

HLE_STDCALL(D3DDevice_SetRenderStateNotInline, 2) {
    if(a[0]>=gpu::kRsMax)return 0;
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    // Consume earlier draws before changing native state or source readback.
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    uint32_t rs = a[0], v = a[1];
    const uint32_t previous=rs==gpu::kRsZEnable?R32(kRenderState+rs*4):0;
    if (rs < gpu::kRsDeferredFirst) {
        uint32_t method = R32(kSimpleEncode + rs * 4) & 0x1FFC;
        SetSimple(method, v);
        W32(kRenderState + rs * 4, v);  // titles read their states back from the library's table
    } else if (rs < gpu::kRsComplexFirst) {
        // The original generic setter always marks its table-selected groups,
        // even when the requested value is unchanged.
        const auto mask=NativeDeferredRenderStateMask(rs);
        W32(kDirtyFlags,R32(kDirtyFlags)|mask);SetComplex(rs,v);
    } else if (rs < gpu::kRsMax) {
        SetComplex(rs, v);
    }
    if(rs==gpu::kRsZEnable)UpdateNativeDepthMode(ctx,previous,v);
    return 0;
}

#define COMPLEX_STATE(name, rs)                       \
    HLE_STDCALL(D3DDevice_SetRenderState_##name, 1) { \
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock); \
        const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending); \
        SetComplex(rs, a[0]);                         \
        return 0;                                     \
    }
COMPLEX_STATE(PSTextureModes, gpu::kRsPsTextureModes)
COMPLEX_STATE(VertexBlend, gpu::kRsVertexBlend)
COMPLEX_STATE(FogColor, gpu::kRsFogColor)
COMPLEX_STATE(FillMode, gpu::kRsFillMode)
COMPLEX_STATE(BackFillMode, gpu::kRsBackFillMode)
COMPLEX_STATE(TwoSidedLighting, gpu::kRsTwoSidedLighting)
COMPLEX_STATE(NormalizeNormals, gpu::kRsNormalizeNormals)
HLE_STDCALL(D3DDevice_SetRenderState_ZEnable, 1) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    const auto previous=R32(kRenderState+gpu::kRsZEnable*4);
    SetComplex(gpu::kRsZEnable,a[0]);UpdateNativeDepthMode(ctx,previous,a[0]);return 0;
}
COMPLEX_STATE(StencilEnable, gpu::kRsStencilEnable)
COMPLEX_STATE(StencilFail, gpu::kRsStencilFail)
COMPLEX_STATE(FrontFace, gpu::kRsFrontFace)
COMPLEX_STATE(CullMode, gpu::kRsCullMode)
COMPLEX_STATE(TextureFactor, gpu::kRsTextureFactor)
COMPLEX_STATE(LogicOp, gpu::kRsLogicOp)
COMPLEX_STATE(EdgeAntiAlias, gpu::kRsEdgeAntiAlias)
COMPLEX_STATE(MultiSampleAntiAlias, gpu::kRsMultiSampleAntiAlias)
COMPLEX_STATE(MultiSampleMask, gpu::kRsMultiSampleMask)
COMPLEX_STATE(MultiSampleMode, gpu::kRsMultiSampleMode)
COMPLEX_STATE(MultiSampleRenderTargetMode, gpu::kRsMultiSampleRenderTargetMode)
COMPLEX_STATE(ShadowFunc, gpu::kRsShadowFunc)
COMPLEX_STATE(LineWidth, gpu::kRsLineWidth)
COMPLEX_STATE(SampleAlpha, gpu::kRsSampleAlpha)
COMPLEX_STATE(Dxt1NoiseEnable, gpu::kRsDxt1NoiseEnable)
COMPLEX_STATE(YuvEnable, gpu::kRsYuvEnable)
COMPLEX_STATE(OcclusionCullEnable, gpu::kRsOcclusionCullEnable)
COMPLEX_STATE(StencilCullEnable, gpu::kRsStencilCullEnable)
COMPLEX_STATE(RopZCmpAlwaysRead, gpu::kRsRopZCmpAlwaysRead)
COMPLEX_STATE(RopZRead, gpu::kRsRopZRead)
COMPLEX_STATE(DoNotCullUncompressed, gpu::kRsDoNotCullUncompressed)

namespace {
void RequireNativeTextureStateLayout(){
    XDK_REQUIRE("native texture state",XDK_KEY(VertexShader_RecordVersion),XDK_KEY(TextureState_Stage),XDK_KEY(CDevice_Size));
    xdk::RequireTextureStateLayout5849(XDK_VertexShader_RecordVersion,kStageStates,XDK_CDevice_Size);
}
xdk::TextureCoordinateMetadata5849 NativeTextureCoordinateMetadata(){
    static const auto metadata=[](){const uint32_t entry=SYM(D3DDevice_SetTextureState_TexCoordIndex);mem::BackingLease lease;
        if(!lease.Contains(entry,0x105))throw std::invalid_argument("Unmapped native texture-coordinate routine");
        const auto* code=static_cast<const uint8_t*>(HostPtr(entry));
        const uint32_t bytes=xdk::TextureCoordinateRoutineBytes5849({code,0x105});
        if(!lease.Contains(entry,bytes))throw std::invalid_argument("Unmapped native texture-coordinate routine");
        auto result=xdk::ReadTextureCoordinateMetadata5849({code,bytes},XDK_CDevice_Size);
        if(!lease.Contains(result.selection,4))throw std::invalid_argument("Unmapped native texture-coordinate selection");return result;}();return metadata;
}
uint32_t StoreNativeTextureState(uint32_t stage,uint32_t type,uint32_t value){
    if(stage>=4||type>=gpu::kTssCount)throw std::invalid_argument("Invalid native texture state");
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);RequireNativeTextureStateLayout();if(type==31)return 0;
    const auto metadata=type==gpu::kTssTexCoordIndex?NativeTextureCoordinateMetadata():xdk::TextureCoordinateMetadata5849{};
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    g_inline_textures.ApiSampler(stage,type);
    g_inline_textures.ApiBump(stage,type);
    if (type == gpu::kTssAlphaKill) g_inline_textures.ApiAlphaKill(stage);
    W32(kTextureState+(stage*kStageStates+type)*4,value);
    if(type==gpu::kTssTexCoordIndex){const auto shadow=xdk::PlanTextureCoordinate5849(stage,value,Dev(metadata.mask_offset),R32(kDirtyFlags));
        *static_cast<uint8_t*>(HostPtr(metadata.selection+stage))=shadow.selection;SetDev(metadata.mask_offset,shadow.mask);W32(kDirtyFlags,shadow.dirty);
    }else if(type<gpu::kTssBumpEnvMat00)W32(kDirtyFlags,R32(kDirtyFlags)|xdk::TextureStateDirty5849(stage,type,value));
    if(type<=gpu::kTssMaxAnisotropy||type==gpu::kTssBorderColor)
        g_native_draw_state.SamplerStageChanged(stage);
    Set(g_state.tss[stage][type],value);if(type>=gpu::kTssAlphaKill&&type<gpu::kTssBumpEnvMat00)g_fixed_pixel_dirty.store(true,std::memory_order_release);return 0;
}
}
HLE_STDCALL(D3DDevice_SetTextureState_TexCoordIndex, 2) {return StoreNativeTextureState(a[0],gpu::kTssTexCoordIndex,a[1]);}
HLE_STDCALL(D3DDevice_SetTextureState_BumpEnv, 3) {
    if(a[1]<gpu::kTssBumpEnvMat00||a[1]>gpu::kTssBumpEnvLOffset)throw std::invalid_argument("Invalid native bump texture state");return StoreNativeTextureState(a[0],a[1],a[2]);
}
HLE_STDCALL(D3DDevice_SetTextureState_BorderColor, 2) {return StoreNativeTextureState(a[0],gpu::kTssBorderColor,a[1]);}
HLE_STDCALL(D3DDevice_SetTextureState_ColorKeyColor, 2) {return StoreNativeTextureState(a[0],gpu::kTssColorKeyColor,a[1]);}
HLE_STDCALL(D3DDevice_SetTextureStageStateNotInline, 3) {return StoreNativeTextureState(a[0],a[1],a[2]);}

// Source API transform numbers are decoded at this boundary. The device copy
// remains unchanged: GetTransform reads it, including all four world matrices.
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetTransform
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetTransform));
#endif
#ifndef HAS_D3DDevice_GetVisibilityTestResult
#define HAS_D3DDevice_GetVisibilityTestResult 0
#endif
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_GetVisibilityTestResult
// (index, result pointer, time stamp pointer). The hardware writes a report once the draws before it finish, without
// the CPU; here reports are written when the runtime looks. A title can wait for one with nothing but this call in its
// loop (DOAX's sun test right after EndVisibilityTest), so when the library's own body finds the slot incomplete and
// the commands have ended a report that is not written yet, the oldest one is waited for on the GPU and written, and
// the body reads the slot again. With nothing outstanding the library's answer stands, D3DERR_TESTINCOMPLETE too.
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_GetVisibilityTestResult));
HLE_STDCALL(D3DDevice_GetVisibilityTestResult, 3) {
    constexpr uint32_t kTestIncomplete = 0x88760828u;
    for (;;) {
        const uint32_t result = InvokeDeviceCpu3925(ctx, GUEST_ORIG(D3DDevice_GetVisibilityTestResult),
            SOURCE_STACK_ARGS(D3DDevice_GetVisibilityTestResult, 3), [] {}, PollNativeVisibilityReports);
        if (result != kTestIncomplete) return result;
        temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        if (!g_backend || !g_visibility_reports.Outstanding()) return result;
        g_visibility_reports.WaitOldest(*g_backend, PublishNativeVisibilityReport);
    }
}
#endif
HLE_STDCALL(D3DDevice_SetTransform, 2) {
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetTransform
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SetTransform),SOURCE_STACK_ARGS(D3DDevice_SetTransform,2),[&]{CaptureDeviceCpu3925();});
#endif
    const uint32_t type=a[0];if(type>=10)return 0;
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    CommitNativeProjection(ctx,[&](auto&m){m.ValidateMatrix(a[1]);xdk::UpdateDeviceTransform(NativeProjectionLayout(),m,type,a[1],ctx.fcw);});
    return 0;
}

#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetMaterial
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetMaterial));
#endif
HLE_STDCALL(D3DDevice_SetMaterial, 1) {
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetMaterial
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SetMaterial),1,[&]{CaptureLightingCpu3925();});
#endif
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    // Earlier inline draws retain the state from before this native update.
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    Load(g_state.material, a[0]);
    return 0;
}

// The older CPU owns sparse indices,default creation and enabled-list order.
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetLight
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetLight));
HLE_STDCALL(D3DDevice_SetLight, 2) {
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SetLight),2,[&]{CaptureLightingCpu3925();});
}
#else
// the XDK keeps its own light lists, the renderer gets a copy
HLE_WRAP(D3DDevice_SetLight, 2) {
    uint32_t i = a[0], l = a[1];
    if (i < 8 && l) {
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
        Set(g_state.lights[i],xdk::ReadLight(HostPtr(l)));
    }
}
#endif
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_LightEnable
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_LightEnable));
HLE_STDCALL(D3DDevice_LightEnable, 2) {
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_LightEnable),2,[&]{CaptureLightingCpu3925();});
}
#else
HLE_WRAP(D3DDevice_LightEnable, 2) {
    uint32_t i = a[0], on = a[1];
    if (i < 8) {
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
        Set(g_state.light_enable, on ? g_state.light_enable | 1u << i : g_state.light_enable & ~(1u << i));
    }
}

#endif

// resources in use

void RequireNativeBindingLayout(){
    XDK_REQUIRE("native resource binding",XDK_KEY(VertexShader_RecordVersion),XDK_KEY(CDevice_Size),XDK_KEY(CDevice_Time),XDK_KEY(CDevice_Textures),XDK_KEY(CDevice_Palettes),XDK_KEY(Stream_Size),XDK_KEY(Stream_Stride),XDK_KEY(Stream_Buffer));
    xdk::RequireBindingLayout5849(XDK_VertexShader_RecordVersion,XDK_CDevice_Size,XDK_CDevice_Time,XDK_CDevice_Textures,XDK_CDevice_Palettes,XDK_Stream_Size,XDK_Stream_Stride,XDK_Stream_Buffer);
}
xdk::BindingMetadata5849 NativeBindingMetadata(xdk::BindingKind5849 kind){
    auto resolve=[](xdk::BindingKind5849 type,uint32_t entry,unsigned bytes){
        mem::BackingLease lease;if(!lease.Contains(entry,bytes))throw std::invalid_argument("Unmapped native binding routine");
        const auto*code=static_cast<const uint8_t*>(HostPtr(entry));
        bytes=xdk::BindingRoutineBytes5849(type,{code,bytes});
        if(!lease.Contains(entry,bytes))throw std::invalid_argument("Unmapped native binding routine");
        const auto metadata=xdk::ReadBindingMetadata5849(type,{code,bytes},entry,XDK_CDevice_Size);
        if(!lease.Contains(metadata.destroy,1))throw std::invalid_argument("Unmapped native binding resource destructor");return metadata;
    };
    switch(kind){
        case xdk::BindingKind5849::Stream:{static const auto m=resolve(kind,SYM(D3DDevice_SetStreamSource),0x81);return m;}
        case xdk::BindingKind5849::Texture:{static const auto m=resolve(kind,SYM(D3DDevice_SetTexture),0x84);return m;}
        case xdk::BindingKind5849::Palette:{static const auto m=resolve(kind,SYM(D3DDevice_SetPalette),0x3f);return m;}
    }
    throw std::invalid_argument("Invalid native binding kind");
}
void ReleaseNativeBinding(X86Context&ctx,uint32_t resource,const xdk::BindingMetadata5849&metadata){
    if(!resource)return;
    // Match the inlined binding release,including the state observed by destruction.
    W32(resource+8,Dev(XDK_CDevice_Time));const uint32_t common=R32(resource)-0x80000;W32(resource,common);
    if(!(common&0x78ffff)){
        if(metadata.destroy_edi){
            struct RestoreEdi{X86Context&ctx;uint32_t saved;~RestoreEdi(){ctx.edi=saved;}}restore{ctx,ctx.edi};
            ctx.edi=resource;CallGuest(ctx,metadata.destroy,{});
        }else CallGuest(ctx,metadata.destroy,{resource});
    }
}

HLE_STDCALL(D3DDevice_SetTexture, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    if(a[0]>=4)throw std::invalid_argument("Invalid native texture stage");RequireNativeBindingLayout();
    const auto metadata=NativeBindingMetadata(xdk::BindingKind5849::Texture);
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    const uint32_t stage=a[0],texture=a[1],old=Dev(kDevTextures+stage*4);
    ReleaseNativeBinding(ctx,old,metadata);SetDev(kDevTextures+stage*4,texture);AddRef(ctx,texture);
    const uint32_t cache=metadata.texture_cache+stage*4;
    const auto shadow=xdk::PlanTextureBinding5849(Dev(cache),R32(kDirtyFlags),old!=0,texture!=0,texture?R32(texture+12):0);
    if(shadow.written){SetDev(cache,shadow.cache);W32(kDirtyFlags,shadow.dirty);}
    g_inline_textures.ApiTexture(stage);
    Set(g_state.textures[stage],texture);return 0;
}

// SetPalette(stage, palette): the colours a P8 texture of the stage looks up
HLE_STDCALL(D3DDevice_SetPalette, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    if(a[0]>=4)throw std::invalid_argument("Invalid native palette stage");RequireNativeBindingLayout();
    const auto metadata=NativeBindingMetadata(xdk::BindingKind5849::Palette);
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    const uint32_t stage=a[0],palette=a[1],old=Dev(kDevPalettes+stage*4);
    ReleaseNativeBinding(ctx,old,metadata);SetDev(kDevPalettes+stage*4,palette);AddRef(ctx,palette);
    g_inline_textures.ApiPalette(stage);Set(g_state.palettes[stage],palette);return 0;
}

// SwitchTexture(method, data, format), fastcall: a swizzled texture of the bound one's shape replaces it. It is
// bound through a header of the stage's own holding the bound texture's fields with the new data and format.
HLE_FASTCALL(D3DDevice_SwitchTexture, 1) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    // Earlier draws keep their bindings, including headers released or reused below.
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    // texture methods from 0x1B00, 0x40 per stage
    uint32_t stage = (((a[0] & 0x1FFC) - 0x1B00) >> 6) & 3, cur = g_state.textures[stage];
    uint32_t& h = g_switch_texture_headers[stage];
    if (!h) h = mem::AllocSystem(20);
    if (cur && cur != h) std::memcpy(HostPtr(h), HostPtr(cur), 20);
    W32(h + 4, a[1]);
    W32(h + 12, a[2]);
    g_inline_textures.ApiTexture(stage);Set(g_state.textures[stage], h);
    return 0;
}

#if TEMP_SOURCE_DEVICE
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetStreamSource));
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
namespace d3d { namespace { static void GuardIndexedStreamPrefix3925(); } }
#endif
#endif
HLE_STDCALL(D3DDevice_SetStreamSource, 3) {
#if TEMP_SOURCE_DEVICE
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    temp_recomp::IndexedSourceCallScope::MaterializeForAccess(ctx.esp,16);
#endif
    const uint32_t index=a[0];  // a register argument does not survive the original
    if(index>=16)throw std::invalid_argument("Invalid older native vertex stream");
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SetStreamSource),SOURCE_STACK_ARGS(D3DDevice_SetStreamSource,3),
        [&]{CaptureStreamCpu3925(index);},GuardIndexedStreamPrefix3925);
#else
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SetStreamSource),SOURCE_STACK_ARGS(D3DDevice_SetStreamSource,3),[&]{CaptureStreamCpu3925(index);});
#endif
#else
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    if(a[0]>=16)throw std::invalid_argument("Invalid native vertex stream");RequireNativeBindingLayout();
    const auto metadata=NativeBindingMetadata(xdk::BindingKind5849::Stream);
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    const uint32_t n=a[0],buffer=a[1],stride=a[2];AddRef(ctx,buffer);
    const uint32_t at=kStreams+n*kStreamSize,old=R32(at+XDK_Stream_Buffer);ReleaseNativeBinding(ctx,old,metadata);
    const uint32_t previous_stride=R32(at+XDK_Stream_Stride);
    W32(at+XDK_Stream_Stride,stride);W32(at+XDK_Stream_Buffer,buffer);
    W32(kDirtyFlags,xdk::StreamBindingDirty5849(R32(kDirtyFlags),previous_stride,stride));
    if(g_direct_inputs.active)g_direct_inputs.regular[n]={buffer,stride};else Set(g_state.streams[n],{buffer,stride});
    g_inline_vertex_inputs.ApiStreams();return 0;
#endif
}

#if XDK_VertexShader_RecordVersion == 3925 && TEMP_RECOMP_NATIVE_INDEXED_PACKER
#define TEMP_RECOMP_STREAM_SYMBOL_(name) #name
#define TEMP_RECOMP_STREAM_SYMBOL(name) TEMP_RECOMP_STREAM_SYMBOL_(name)
extern "C" void temp_recomp_observed_stream_3925(X86Context&,uint8_t*)
    __attribute__((alias(TEMP_RECOMP_STREAM_SYMBOL(GUEST(D3DDevice_SetStreamSource)))));
#undef TEMP_RECOMP_STREAM_SYMBOL
#undef TEMP_RECOMP_STREAM_SYMBOL_
#endif

HLE_STDCALL(D3DDevice_SetIndices, 2) {
    XDK_REQUIRE("d3d", XDK_DATA(D3D_IndexData));
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    // Earlier draws keep their bindings, including headers released or reused below.
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    uint32_t ib = a[0];
    uint32_t old = Dev(kDevIndexBuffer);
    AddRef(ctx, ib);
    W32(kIndexData, ib ? R32(ib + 4) : 0);
    SetDev(kDevIndexBuffer, ib);
    SetDev(kDevBaseVertex, a[1]);
    Release(ctx, old);
    Set(g_state.index_buffer, ib);
    Set(g_state.index_data, ib ? R32(ib + 4) : 0);
    Set(g_state.base_vertex, g_direct_inputs.active ? 0u : a[1]);
    return 0;
}

// shaders

#if TEMP_SOURCE_DEVICE_5849 && HAS_D3DDevice_CreateVertexShader
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_CreateVertexShader));
#endif
HLE_STDCALL(D3DDevice_CreateVertexShader, 4) {
    uint32_t decl = a[0], func = a[1], out = a[2];
#if TEMP_SOURCE_DEVICE_5849 && HAS_D3DDevice_CreateVertexShader
    // Link-time code generation copies the delete into the title, which then frees the record through its own
    // allocator. So the original makes the record and the native shader goes with the handle, deleted or not, until
    // the next record at that address takes its place. The original reads no device state.
    const auto stack = ctx.esp;
    GUEST_ORIG(D3DDevice_CreateVertexShader)(ctx, kernel::g_base);
    if (ctx.esp != stack + 5 * 4) throw std::logic_error("Vertex shader creation stack contract changed");
    ctx.esp = stack;
    const uint32_t created = ctx.eax;
    if (int32_t(created) < 0) return created;
#endif
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    auto vs = std::make_shared<gpu::VertexShader>();
    XDK_REQUIRE("native shader records",XDK_KEY(VertexShader_RecordVersion));
    if(XDK_VertexShader_RecordVersion!=5849&&!TEMP_SOURCE_DEVICE)
        throw std::invalid_argument("Native shader record layout is unsupported");
    if(decl)vs->decl=xdk::ReadVertexDeclaration([&](size_t n){return R32(decl+uint32_t(n)*4);});
    if (func) {
        uint32_t hdr = R32(func);
        vs->program_type = hdr & 0xFFFF;
        uint32_t n = hdr >> 16;
        for (uint32_t i = 0; i < n * 4; i++) vs->program.push_back(R32(func + 4 + i * 4));
    }
    auto record=xdk::BuildShaderRecord(XDK_VertexShader_RecordVersion,vs->decl,vs->program,vs->program_type,func!=0,a[3]);
    gpu::ParseDeclaration(*vs);
    // Input records and effective constant addresses follow the source library,
    // including stream restarts and contiguous constant-token address elision.
    for(unsigned reg=0;reg<16;++reg){const auto at=xdk::ShaderInputRecordOffset(XDK_VertexShader_RecordVersion,reg,func!=0)/4;
        const auto format=record.words[at+2];vs->inputs[reg]=format==2?gpu::VertexShader::Input{}:
            gpu::VertexShader::Input{int(record.words[at]),record.words[at+1],format};}
    vs->constants=std::move(record.constants);
    if(!xdk::CaptureVertexLayout(*vs,true,g_backend&&g_backend->SupportsHostVertexLayouts()))
        throw std::invalid_argument("Native vertex declaration is unsupported;source fallback is unavailable");
    const bool has_program=!vs->program.empty();
    xdk::CaptureVertexProgram(*vs,true,g_backend&&g_backend->SupportsHostVertexPrograms());
    if(has_program&&!vs->native_program)
        throw std::invalid_argument("Native vertex program is unsupported;source fallback is unavailable");
    // A preparation hint cannot change creation, handles or ordinary drawing.
    // It owns any queued source and must not retain this mutable wrapper.
    if(g_backend)try {
        static const bool prepare=[] {const char*p=std::getenv("TEMP_RECOMP_ASYNC_SHADER_PREPARE");return p&&p[0]=='1'&&!p[1];}();
        if(prepare) g_graphics_device.PrepareVertexShader(*vs);
    }catch(...) {LOG_FIRST(1,"native shader preparation unavailable; ordinary compilation retained");}

#if TEMP_SOURCE_DEVICE_5849
    vs->handle = R32(out);
    if (g_vs.contains(vs->handle)) g_immediate_shader_views.EraseHandle(vs->handle);
    g_vs[vs->handle] = vs;
#else
    uint32_t rec = mem::AllocSystem(uint32_t(record.words.size()*4),16);
    if(!rec)return 0x8007000e;
    std::memcpy(HostPtr(rec),record.words.data(),record.words.size()*4);
    vs->handle = rec | 1;
    g_vs[vs->handle] = vs;
    W32(out, vs->handle);
#endif
    LOG_FIRST(64, "d3d: vertex shader %08X, %zu decl tokens, %zu instructions, type %X", vs->handle, vs->decl.size(),
              xdk::SourceVertexWords(*vs).size() / 4, vs->program_type);
    return 0;
}

#if TEMP_SOURCE_DEVICE_5849 && HAS_D3DDevice_DeleteVertexShader
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_DeleteVertexShader));
#endif
HLE_STDCALL(D3DDevice_DeleteVertexShader, 1) {
#if TEMP_SOURCE_DEVICE_5849 && HAS_D3DDevice_DeleteVertexShader
    const uint32_t handle = a[0];
    if (R32(handle & ~1u) == 1) {
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        g_immediate_shader_views.EraseHandle(handle);
        g_vs.erase(handle);
    }
    GUEST_ORIG(D3DDevice_DeleteVertexShader)(ctx, kernel::g_base);
    ctx.esp -= (SOURCE_STACK_ARGS(D3DDevice_DeleteVertexShader, 1) + 1) * 4;
    return ctx.eax;
#else
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    auto it = g_vs.find(a[0]);
    if (it != g_vs.end()) {
        const uint32_t record=a[0]&~1u,references=R32(record)-1;
        W32(record,references);
        if(!references){g_immediate_shader_views.EraseHandle(a[0]);mem::FreeSystem(record);g_vs.erase(it);}
    }
    return 0;
#endif
}

// (handle, data, size in and out): the program as it was given, the size alone without data or room
HLE_STDCALL(D3DDevice_GetVertexShaderFunction, 3) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    auto it = g_vs.find(a[0]);
    const std::span<const uint32_t> program=it==g_vs.end()?std::span<const uint32_t>{}:xdk::SourceVertexWords(*it->second);
    uint32_t words = uint32_t(program.size());
    uint32_t need = words ? 4 + words * 4 : 0, room = R32(a[2]);
    W32(a[2], need);
    if (need > room) return a[1] ? 0x88760867 : 0;  // D3DERR_MOREDATA
    if (!a[1] || !need) return 0;
    W32(a[1], it->second->program_type | words / 4 << 16);
    for (uint32_t i = 0; i < words; i++) W32(a[1] + 4 + i * 4, program[i]);
    return 0;
}

namespace {
void RequireNativeShaderSelection(){
    XDK_REQUIRE("native shader selection",XDK_KEY(VertexShader_RecordVersion),XDK_KEY(VertexProgram_Slots),
        XDK_KEY(CDevice_VertexShader),XDK_KEY(CDevice_VertexShaderHandle),XDK_KEY(CDevice_VertexProgramStart),
        XDK_KEY(CDevice_VertexProgram),XDK_KEY(CDevice_Flags));
    if(XDK_VertexShader_RecordVersion!=5849||XDK_VertexProgram_Slots!=136)
        throw std::invalid_argument("Native shader selection layout is unsupported");
}
auto NativeProgramFactory(std::vector<gpu::VertexInstruction>&&code){return gpu::CreateNativeVertexProgram(std::move(code));}
struct PreparedNativeFvfSystem {
    std::shared_ptr<const gpu::VertexProgram>program;
    std::array<std::array<uint32_t,4>,2>constants;
};
std::optional<PreparedNativeFvfSystem> PrepareNativeFvfSystem(uint32_t flags,uint16_t precision){
    if(!(flags&2))return {};
    XDK_REQUIRE("native fixed system program",XDK_DATA(D3D_FvfProgramNoFog),XDK_DATA(D3D_FvfProgramFogCompact),
        XDK_DATA(D3D_FvfProgramFog),XDK_DATA(D3D_FvfUnit),XDK_DATA(D3D_FvfBiasDefault),XDK_DATA(D3D_FvfBiasAlternate),
        XDK_KEY(CDevice_FvfDepthLimit),XDK_KEY(CDevice_ZScale),XDK_KEY(CDevice_SuperSampleX),
        XDK_KEY(CDevice_SuperSampleY),XDK_KEY(CDevice_ScreenSpaceOffset));
    xdk::FvfSystemInputs inputs;inputs.shader_flags=flags;inputs.device_flags=Dev(XDK_CDevice_Flags);
    inputs.fog_table_mode=R32(kRenderState+gpu::kRsFogTableMode*4);inputs.z_enable=R32(kRenderState+gpu::kRsZEnable*4);
    inputs.multisample=R32(kRenderState+gpu::kRsMultiSampleAntiAlias*4);
    inputs.super_x=Dev(XDK_CDevice_SuperSampleX);inputs.super_y=Dev(XDK_CDevice_SuperSampleY);inputs.z_scale=Dev(XDK_CDevice_ZScale);
    inputs.depth_limit=Dev(XDK_CDevice_FvfDepthLimit);inputs.offset_x=Dev(XDK_CDevice_ScreenSpaceOffset);inputs.offset_y=Dev(XDK_CDevice_ScreenSpaceOffset+4);
    inputs.unit=R32(SYM(D3D_FvfUnit));inputs.bias_default=R32(SYM(D3D_FvfBiasDefault));inputs.bias_alternate=R32(SYM(D3D_FvfBiasAlternate));
    inputs.precision=precision;auto plan=*xdk::PlanFvfSystemProgram(inputs);
    auto program=g_fvf_system_programs.Capture(plan,[](unsigned variant,unsigned word){
        constexpr uint32_t addresses[]={SYM(D3D_FvfProgramNoFog),SYM(D3D_FvfProgramFogCompact),SYM(D3D_FvfProgramFog)};
        return R32(addresses[variant]+word*4);
    },NativeProgramFactory);
    return PreparedNativeFvfSystem{std::move(program),plan.constants};
}
void PublishNativeFvfConstants(const PreparedNativeFvfSystem&system){
    // The source system producer uploads these values directly;it does NOT
    // update either the CPU constant mirror or the device program shadow.
    for(unsigned reg=0;reg<2;++reg){std::array<float,4>value;std::memcpy(value.data(),system.constants[reg].data(),16);Set(g_state.vsc[reg],value);}
}
void PublishPreparedNativeFvfSystem(const PreparedNativeFvfSystem&system){
    g_shader_bindings.UploadSystem(system.program,NativeProgramFactory);g_inline_vertex_program.Reset();PublishNativeFvfConstants(system);
    if(g_shader_bindings.Active())Set(g_state.vs,g_shader_bindings.Selected());
}
void RefreshNativeFvfSystem(uint16_t precision){
    RequireNativeShaderSelection();const auto shader=Dev(XDK_CDevice_VertexShader);
    if(!shader)throw std::invalid_argument("Native fixed producer has no shader record");
    auto system=PrepareNativeFvfSystem(R32(shader+4),precision);if(!system)return;
    PublishPreparedNativeFvfSystem(*system);
}

#if HAS_TEMP_D3DDeferredFogState
void PublishNativeDeferredFog(X86Context&ctx){
    XDK_REQUIRE("native complete deferred fog",XDK_DATA(TEMP_D3DDeferredFogState),XDK_DATA(D3D_FogUnit),
        XDK_DATA(D3D_FogLinearEqual),XDK_DATA(D3D_FogExponentialScale),XDK_DATA(D3D_FogSquaredScale),XDK_KEY(CDevice_PixelShader));
    ReadNativeReturnData(kRenderState+gpu::kRsFogEnable*4,24);
    ReadNativeReturnData(kRenderState+gpu::kRsSpecularEnable*4,4);
    ReadNativeReturnData(kDevice+XDK_CDevice_PixelShader,8);
    // These writes precede the native group in source order. Publish their
    // immutable pixel program before preparing this operation's final blend.
    g_inline_pixel_program.Publish(g_state_data,g_compat_simple);
    xdk::DeferredFogInputs5849 in;
    in.enabled=R32(kRenderState+gpu::kRsFogEnable*4);in.table_mode=R32(kRenderState+gpu::kRsFogTableMode*4);
    in.start=R32(kRenderState+gpu::kRsFogStart*4);in.end=R32(kRenderState+gpu::kRsFogEnd*4);
    in.density=R32(kRenderState+gpu::kRsFogDensity*4);in.range=R32(kRenderState+gpu::kRsRangeFogEnable*4);
    in.specular=R32(kRenderState+gpu::kRsSpecularEnable*4);in.pixel_shader=Dev(XDK_CDevice_PixelShader);in.final_inputs=Dev(XDK_CDevice_PixelShader+4);
    in.unit=R32(SYM(D3D_FogUnit));in.linear_equal=R32(SYM(D3D_FogLinearEqual));
    in.exponential_scale=R32(SYM(D3D_FogExponentialScale));in.squared_scale=R32(SYM(D3D_FogSquaredScale));in.precision=ctx.fcw;
    struct Host{
        const xdk::DeferredFogInputs5849&in;X86Context&ctx;
        struct Prepared{std::optional<PreparedNativeFvfSystem>system;std::shared_ptr<gpu::PixelShader>pixel;};
        std::shared_ptr<gpu::PixelShader>pixel;
        Prepared PrepareFixedSystem(){
            RequireNativeShaderSelection();const auto shader=Dev(XDK_CDevice_VertexShader);
            if(!shader)throw std::invalid_argument("Native fog has no shader record");
            auto system=PrepareNativeFvfSystem(R32(shader+4),in.precision);
            auto final=(!in.pixel_shader||!in.final_inputs)?g_inline_pixel_program.PrepareDefaultFinal(g_state,in.enabled!=0,in.specular!=0):nullptr;
            return {std::move(system),std::move(final)};
        }
        void PublishFixedSystem(Prepared prepared){pixel=std::move(prepared.pixel);if(prepared.system)PublishPreparedNativeFvfSystem(*prepared.system);}
        void PublishFog(const xdk::DeferredFogPlan5849&plan){g_inline_fog.Publish(plan);}
        void PublishFinal(bool fog,bool specular){g_inline_pixel_program.PublishDefaultFinal(g_state_data,g_compat_simple,std::move(pixel),fog,specular);g_inline_fog.PublishFinal(fog,specular);}
        void PublishComparison(uint16_t bits){ctx.fsw=uint16_t((ctx.fsw&~0x4500u)|bits);}
    }host{in,ctx,{}};
    xdk::PublishDeferredFog5849(in,host);
}
#endif
void CommitRequestedFog(X86Context&ctx){
#if HAS_TEMP_D3DDeferredFogState
    ReadNativeReturnData(kDirtyFlags,4);
    if(R32(kDirtyFlags)&0x2000u){
        PublishNativeDeferredFog(ctx);
        // The complete fog operation has run;other original dirty groups stay.
        W32(kDirtyFlags,R32(kDirtyFlags)&~0x2000u);
    }
#else
    (void)ctx;
#endif
}

void RequireNativeShaderUpload(const gpu::VertexShader&source){
    // Fixed programs and declarations do not write the CPU constant mirror.
    // Require it only when this upload actually publishes declaration constants.
    if(!(Dev(XDK_CDevice_Flags)&0x10)&&!source.constants.empty())
        XDK_REQUIRE("native shader constant mirror",XDK_DATA(D3D_VertexShaderConstants));
}
void PublishShaderUpload(const gpu::VertexShader&source,uint32_t first){
    RequireNativeShaderUpload(source);
    // Native API uploads replace the hardware cursor. Require a fresh explicit
    // source LOAD before accepting another raw packet train.
    if(!xdk::SourceVertexWords(source).empty())g_inline_vertex_program.Reset();
    // These CPU mirrors are observable by recompiled library code. Rendering
    // receives semantic owners and constants directly,never this record stream.
    if(!(Dev(XDK_CDevice_Flags)&0x10)){
        const auto words=xdk::SourceVertexWords(source);
        if(!words.empty())std::memcpy(HostPtr(kDevice+XDK_CDevice_VertexProgram+first*16),words.data(),words.size()*4);
        for(const auto&[reg,value]:source.constants)std::memcpy(HostPtr(SYM(D3D_VertexShaderConstants)+reg*16),value.data(),16);
    }
    for(const auto&[reg,value]:source.constants){Set(g_state.vsc[reg],value);CentreVsConstant(reg);}
}
void MirrorShaderSelection(uint32_t handle,uint32_t first){
    if(handle){
        g_inline_vertex_inputs.Reset();
        const auto previous=Dev(XDK_CDevice_VertexShader),next=handle-1;
        const auto old_flags=previous?R32(previous+4):0,new_flags=R32(next+4);
        SetDev(XDK_CDevice_VertexShader,next);SetDev(XDK_CDevice_VertexShaderHandle,handle);
        W32(kDirtyFlags,R32(kDirtyFlags)|0x70|(((old_flags^new_flags)&0x13)?0x1000:0));
    }
    SetDev(XDK_CDevice_VertexProgramStart,first);g_inline_vertex_selection.ApiSelected(first);
}
#if HAS_D3D_DirectVertexShader && HAS_D3DDevice_SelectVertexShaderDirect
// The direct functions' record (D3D_DirectVertexShader, found in SelectVertexShaderDirect). Both direct bodies are
// checked once to write its rows and continue in the functions replaced here.
uint32_t DirectVertexRecord(){
    static const uint32_t record=[]{
        const uint32_t at=SYM(D3D_DirectVertexShader);
        auto check=[&](uint32_t entry,bool input){
            mem::BackingLease lease;
            if(!lease.Contains(entry,0x37)||!lease.Contains(at,0x114))throw std::invalid_argument("Unmapped direct vertex input record/producer");
            return xdk::DirectVertexProducerTarget5849({static_cast<const uint8_t*>(HostPtr(entry)),0x37},entry,at,input);
        };
        if(check(SYM(D3DDevice_SelectVertexShaderDirect),false)!=SYM(D3DDevice_SelectVertexShader))
            throw std::invalid_argument("Direct vertex shader selection continues in an unknown function");
#if HAS_D3DDevice_SetVertexShaderInputDirect
        if(check(SYM(D3DDevice_SetVertexShaderInputDirect),true)!=SYM(D3DDevice_SetVertexShaderInput))
            throw std::invalid_argument("Direct vertex inputs continue in an unknown function");
#endif
        return at;
    }();
    return record;
}
// The record's rows as a declaration. Titles switch between a few tables at every draw, so equal rows keep one
// immutable owner (bounded).
std::shared_ptr<gpu::VertexShader> DirectRecordDeclaration(){
    const uint32_t record=DirectVertexRecord();
    xdk::VertexInputTable5849 table;
    {
        mem::BackingLease lease;
        if(!lease.Contains(record,0x114))throw std::invalid_argument("Unmapped direct vertex input record");
        if(R32(record+4)&1)throw std::invalid_argument("Native input-table state/read-write mode is unsupported");
        std::memcpy(table.data(),HostPtr(record+0x14),sizeof(table));
    }
    static std::unordered_map<uint64_t,std::pair<xdk::VertexInputTable5849,std::shared_ptr<gpu::VertexShader>>> owners;
    const uint64_t key=gpu::Hash(table.data(),sizeof(table));
    if(auto it=owners.find(key);it!=owners.end()&&it->second.first==table)return it->second.second;
    auto declaration=xdk::CaptureVertexInputTable5849(table,record|1u);
    if(owners.size()>=256)owners.clear();
    owners[key]={table,declaration};
    return declaration;
}
// The title's table copied into the record as the direct functions do; exact aliasing only, as TEMP_VertexInputSelect.
void CopyDirectRows(uint32_t record,uint32_t pointer){
    const uint32_t destination=record+0x14,bytes=sizeof(xdk::VertexInputTable5849);
    mem::BackingLease lease;
    if(!lease.Contains(pointer,bytes)||!lease.Contains(destination,bytes))throw std::invalid_argument("Unmapped direct vertex input table");
    if(pointer!=destination&&uint64_t(pointer)<uint64_t(destination)+bytes&&uint64_t(destination)<uint64_t(pointer)+bytes)
        throw std::invalid_argument("Partially overlapping direct vertex input table");
    std::memmove(HostPtr(destination),HostPtr(pointer),bytes);
}
#endif
std::shared_ptr<gpu::VertexShader> ResolveNativeVertexDeclaration(uint32_t handle){
#if HAS_D3D_VertexInputShader && HAS_TEMP_VertexInputSelect
    if(handle==(SYM(D3D_VertexInputShader)|1u)){
        XDK_REQUIRE("native input-table record",XDK_DATA(D3D_VertexInputShader),XDK_DATA(TEMP_VertexInputSelect));
        xdk::VertexInputTable5849 table;
        {
            mem::BackingLease lease;const auto entry=SYM(TEMP_VertexInputSelect),record=SYM(D3D_VertexInputShader);
            if(!lease.Contains(entry,0x24)||!lease.Contains(record,0x114))
                throw std::invalid_argument("Unmapped native input-table record/producer");
            xdk::RequireVertexInputProducer5849({static_cast<const uint8_t*>(HostPtr(entry)),0x24},record);
            if(R32(record+4)&1)throw std::invalid_argument("Native input-table state/read-write mode is unsupported");
            std::memcpy(table.data(),HostPtr(record+0x14),sizeof(table));
        }
        return xdk::CaptureVertexInputTable5849(table,handle);
    }
#endif
#if HAS_D3D_DirectVertexShader && HAS_D3DDevice_SelectVertexShaderDirect
    if(handle==(SYM(D3D_DirectVertexShader)|1u))return DirectRecordDeclaration();
#endif
    auto it=g_vs.find(handle);
    if(it==g_vs.end())throw std::invalid_argument("Unknown native vertex declaration handle");
    return it->second;
}
uint32_t SelectNativeVertexShader(uint32_t handle,uint32_t first,std::shared_ptr<gpu::VertexShader>declaration=nullptr){
    RequireNativeShaderSelection();
    if(first>=XDK_VertexProgram_Slots)throw std::out_of_range("Native program entry exceeds slot storage");
    if(handle&&!declaration)declaration=ResolveNativeVertexDeclaration(handle);
    const auto current=Dev(XDK_CDevice_VertexShader),old_flags=current?R32(current+4):0;
    const auto flags=handle?R32(handle-1+4):old_flags;
    if(flags&1)throw std::invalid_argument("Native state/read-write shader mode is unsupported");
    Walk(Dev(kDevPush));
    const bool mode=g_shader_bindings.Active()||g_inline_vertex_selection.Source()||(handle&&((flags^old_flags)&0x13));
    auto selected=g_shader_bindings.Select(std::move(declaration),first,NativeProgramFactory,mode);
    MirrorShaderSelection(handle,first);Set(g_state.vs,std::move(selected));
    if(handle)Set(g_state.vs_handle,handle);return 0;
}

}
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetVertexShader
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetVertexShader));
#endif
HLE_STDCALL(D3DDevice_SetVertexShader, 1) {
#if TEMP_SOURCE_DEVICE && HAS_D3DDevice_SetVertexShader
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SetVertexShader),SOURCE_STACK_ARGS(D3DDevice_SetVertexShader,1),[&]{CaptureDeviceCpu3925(true);});
#endif
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNativeShaderSelection();
    const uint32_t h=a[0];std::shared_ptr<gpu::VertexShader>source;
    if(h&1)source=ResolveNativeVertexDeclaration(h);
    const uint32_t source_flags=(h&1)?R32(h-1+4):0;
    if(source_flags&1)throw std::invalid_argument("Native state/read-write shader mode is unsupported");
    if(source_flags&0x10)RequireNativeShaderUpload(*source);
    Walk(Dev(kDevPush));
    if(source_flags&0x10){
        auto selected=g_shader_bindings.SetProgram(source,NativeProgramFactory);
        PublishShaderUpload(*source,0);MirrorShaderSelection(h,0);Set(g_state.vs,std::move(selected));
    }else{
        uint32_t next;
        const uint32_t previous=Dev(XDK_CDevice_VertexShader),old_flags=previous?R32(previous+4):0,old_dimensions=previous?R32(previous+0x10):0;
        if(h&1)next=h-1;
        else{
            XDK_REQUIRE("native fixed shader records",XDK_DATA(D3D_FvfShader));next=SYM(D3D_FvfShader);
            xdk::UpdateFvfRecord5849(h,[&](uint32_t offset){return R32(next+offset);},[&](uint32_t offset,uint32_t v){W32(next+offset,v);});
        }
        const auto flags=R32(next+4),dimensions=R32(next+0x10);
        W32(kDirtyFlags,R32(kDirtyFlags)|0x70|(old_dimensions!=dimensions?0x400:0)|(old_flags!=flags?0x1600:0));
        SetDev(XDK_CDevice_VertexShader,next);SetDev(XDK_CDevice_VertexShaderHandle,h);SetDev(XDK_CDevice_VertexProgramStart,0);
        auto system=PrepareNativeFvfSystem(flags,ctx.fcw);
        if(!(h&1))source=g_fvf_layouts.Capture(h,system?system->program:nullptr);
        g_shader_bindings.Fixed(source,system?system->program:nullptr);
        if(system){g_inline_vertex_program.Reset();PublishNativeFvfConstants(*system);}
        Set(g_state.vs,g_shader_bindings.Selected());
    }
    Set(g_state.vs_handle,h);g_inline_vertex_selection.Reset();g_inline_vertex_inputs.Reset();return 0;
}

namespace {
// Preserve order when an inlined packet writer and a native XDK setter are
// mixed: earlier scratch writes must not overwrite this newer direct update.
void ApplyNativeVsConstants(uint32_t reg, uint32_t src, uint32_t count) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if(diag::Perf()) {
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantCalls);
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantVectors,
            reg<kVscCount?std::min(count,kVscCount-reg):0);
    }
    temp_recomp::WriteOrderedConstantVectors(reg, count, kVscCount,
        [] { Walk(Dev(kDevPush)); },
        [&](uint32_t r, uint32_t i) {
            Load(g_state.vsc[r], src + i * 16);
            CentreVsConstant(r);
        });
    if(count)g_inline_constants.Observe(reg,count<=UINT32_MAX/4?count*4:UINT32_MAX);
}

// The library's CPU copy of the constants (D3D_VertexShaderConstants, 16 bytes a register), as the original setters
// write it: CreateStateBlock and CaptureStateBlock copy it, ApplyStateBlock sends that copy back to the GPU. A title
// that sets a constant once and saves and restores its state around D3DX effect passes otherwise gets zeros back
// (Midnight Club 3's bone index scale, c9: every vertex took the first bone).
void MirrorNativeVsConstants(uint32_t reg, uint32_t src, uint32_t dwords) {
    XDK_REQUIRE("native shader constant mirror", XDK_DATA(D3D_VertexShaderConstants));
    if(!dwords)return;
    if(reg>=kVscCount||dwords>(kVscCount-reg)*4)throw std::out_of_range("Vertex shader constants outside the library's copy");
    std::memmove(HostPtr(SYM(D3D_VertexShaderConstants)+reg*16),HostPtr(src),size_t(dwords)*4);
}
}

// (register, source, dword count) in ecx/edx/stack. The original copies the dwords into the library's constant copy
// unless the device is pure, then tail-calls SetVertexShaderConstantNotInlineFast, which writes only the GPU's.
HLE_FASTCALL(D3DDevice_SetVertexShaderConstant1Fast, 1) {
    if(!(Dev(XDK_CDevice_Flags)&0x10))MirrorNativeVsConstants(a[0], a[1], a[2]);
    ApplyNativeVsConstants(a[0], a[1], a[2] / 4);
    return 0;
}

// The inline setters write the library's copy on every device, pure or not.
HLE_FASTCALL(D3DDevice_SetVertexShaderConstant1, 0) {
    MirrorNativeVsConstants(a[0], a[1], 4);
    ApplyNativeVsConstants(a[0], a[1], 1);
    return 0;
}

HLE_FASTCALL(D3DDevice_SetVertexShaderConstant4, 0) {
    MirrorNativeVsConstants(a[0], a[1], 16);
    ApplyNativeVsConstants(a[0], a[1], 4);
    return 0;
}

HLE_FASTCALL(D3DDevice_SetVertexShaderConstantNotInlineFast, 1) {
    ApplyNativeVsConstants(a[0], a[1], a[2] / 4);
    return 0;
}

HLE_STDCALL(D3DDevice_LoadVertexShader, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);RequireNativeShaderSelection();
    auto it=g_vs.find(a[0]);if(it==g_vs.end())throw std::invalid_argument("Unknown native vertex shader upload handle");
    RequireNativeShaderUpload(*it->second);
    Walk(Dev(kDevPush));g_shader_bindings.Load(*it->second,a[1],NativeProgramFactory);
    PublishShaderUpload(*it->second,a[1]);
    if(g_shader_bindings.Active())Set(g_state.vs,g_shader_bindings.Selected());
    return 0;
}
#if TEMP_SOURCE_DEVICE_5849 && HAS_D3DDevice_SelectVertexShader
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SelectVertexShader));
#endif
HLE_STDCALL(D3DDevice_SelectVertexShader, 2) {
#if TEMP_SOURCE_DEVICE_5849 && HAS_D3DDevice_SelectVertexShader
    const bool declares=a[0]!=0;
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SelectVertexShader),SOURCE_STACK_ARGS(D3DDevice_SelectVertexShader,2),
        [&]{CaptureDeviceCpu3925(declares);});
#endif
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    return SelectNativeVertexShader(a[0],a[1]);
}
#if HAS_TEMP_VertexInputSelect
HLE_STDCALL(TEMP_VertexInputSelect, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);RequireNativeShaderSelection();
    const uint32_t first=a[0],pointer=a[1];
    if(first>=XDK_VertexProgram_Slots)throw std::out_of_range("Native program entry exceeds slot storage");
    if(!pointer)return SelectNativeVertexShader(0,first);
    XDK_REQUIRE("native input-table record",XDK_DATA(D3D_VertexInputShader));
    const uint32_t record=SYM(D3D_VertexInputShader),destination=record+0x14;
    xdk::VertexInputTable5849 table;
    {
        mem::BackingLease lease;const auto entry=SYM(TEMP_VertexInputSelect);
        if(!lease.Contains(entry,0x24)||!lease.Contains(record,0x114)||!lease.Contains(pointer,sizeof(table)))
            throw std::invalid_argument("Unmapped native input table");
        xdk::RequireVertexInputProducer5849({static_cast<const uint8_t*>(HostPtr(entry)),0x24},record);
        // Exact alias is valid. Partial overlap needs the source REP MOVSD
        // propagation semantics and is outside this reviewed native contract.
        if(pointer!=destination&&uint64_t(pointer)<uint64_t(destination)+sizeof(table)&&
           uint64_t(destination)<uint64_t(pointer)+sizeof(table))
            throw std::invalid_argument("Partially overlapping native input table");
        std::memcpy(table.data(),HostPtr(pointer),sizeof(table));
    }
    auto declaration=xdk::CaptureVertexInputTable5849(table,record|1u);
    if(R32(record+4)&1)throw std::invalid_argument("Native input-table state/read-write mode is unsupported");
    // Match the source CPU publication order; queued native owners are immutable.
    std::memcpy(HostPtr(destination),table.data(),sizeof(table));
    return SelectNativeVertexShader(record|1u,first,std::move(declaration));
}
#endif
#if HAS_D3DDevice_LoadVertexShaderProgram
// D3DDevice_LoadVertexShaderProgram(function, address): LoadVertexShader's upload from the title's own program
// words (header: type in the low word, instruction count in the high word), not a created shader. A program
// loaded again from unchanged words keeps its owner (bounded).
std::shared_ptr<gpu::VertexShader> LoadedVertexProgram(uint32_t function){
    static std::unordered_map<uint32_t,std::shared_ptr<gpu::VertexShader>> programs;
    uint32_t header;std::vector<uint32_t> words;
    {
        mem::BackingLease lease;
        if(!lease.Contains(function,4))throw std::invalid_argument("Unmapped native vertex program");
        header=R32(function);const uint32_t count=header>>16;
        if(count>XDK_VertexProgram_Slots)throw std::out_of_range("Native vertex program exceeds slot storage");
        if(!lease.Contains(function+4,count*16))throw std::invalid_argument("Unmapped native vertex program");
        const auto* at=static_cast<const uint32_t*>(HostPtr(function+4));
        if(auto it=programs.find(function);it!=programs.end()&&it->second->program_type==(header&0xFFFF)){
            const auto old=xdk::SourceVertexWords(*it->second);
            if(old.size()==size_t(count)*4&&!std::memcmp(old.data(),at,size_t(count)*16))return it->second;
        }
        words.assign(at,at+size_t(count)*4);
    }
    auto program=std::make_shared<gpu::VertexShader>();program->program_type=header&0xFFFF;program->program=std::move(words);
    xdk::CaptureVertexProgram(*program,true,g_backend&&g_backend->SupportsHostVertexPrograms());
    if(!program->native_program)throw std::invalid_argument("Native vertex program is unsupported;source fallback is unavailable");
    if(programs.size()>=1024)programs.clear();
    programs[function]=program;return program;
}
HLE_STDCALL(D3DDevice_LoadVertexShaderProgram, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);RequireNativeShaderSelection();
    if(a[1]>=XDK_VertexProgram_Slots)throw std::out_of_range("Native program entry exceeds slot storage");
    auto source=LoadedVertexProgram(a[0]);
    Walk(Dev(kDevPush));g_shader_bindings.Load(*source,a[1],NativeProgramFactory);
    PublishShaderUpload(*source,a[1]);
    if(g_shader_bindings.Active())Set(g_state.vs,g_shader_bindings.Selected());
    return 0;
}
#endif
#if HAS_D3D_DirectVertexShader && HAS_D3DDevice_SelectVertexShaderDirect
// D3DDevice_SelectVertexShaderDirect(rows, address): the rows go into the direct record, then SelectVertexShader.
HLE_STDCALL(D3DDevice_SelectVertexShaderDirect, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);RequireNativeShaderSelection();
    if(a[1]>=XDK_VertexProgram_Slots)throw std::out_of_range("Native program entry exceeds slot storage");
    if(!a[0])return SelectNativeVertexShader(0,a[1]);
    const uint32_t record=DirectVertexRecord();
    CopyDirectRows(record,a[0]);
    return SelectNativeVertexShader(record|1u,a[1],DirectRecordDeclaration());
}
#endif
#if HAS_D3DDevice_SetVertexShaderInput
// Undo the inputs: the stream table's bindings and base vertex apply again.
void EndDirectInputs(){
    if(!g_direct_inputs.active)return;
    for(unsigned i=0;i<16;++i)Set(g_state.streams[i],g_direct_inputs.regular[i]);
    if(g_direct_inputs.combined&&g_state.vs==g_direct_inputs.combined)Set(g_state.vs,g_direct_inputs.selected);
    g_direct_inputs={};
    Set(g_state.base_vertex,Dev(kDevBaseVertex));g_inline_vertex_inputs.Reset();
}
// A {buffer, stride, offset} input as a stream: its data from the buffer's address plus the offset, read through
// the whole guest window, as the original sent the address at this call.
gpu::State::Stream DirectStream(const xdk::DirectStreamInput5849& input){
    static const gpu::VertexMemoryWindow window{static_cast<const uint8_t*>(HostPtr(0)),uint64_t(1)<<32};
    const uint32_t at=mem::VirtualFromPhysical(R32(input.buffer+4))+input.offset;
    return {input.buffer,input.stride,static_cast<const uint8_t*>(HostPtr(at)),&window};
}
// The original's release of a held buffer (0x4983E8): the device time stamped, one device reference dropped, the
// buffer destroyed when no reference is left.
void ReleaseDirectInput(X86Context& ctx,uint32_t buffer){
    W32(buffer+8,Dev(XDK_CDevice_Time));const uint32_t common=R32(buffer)-0x80000;W32(buffer,common);
    if(!(common&0x78ffff))CallGuest(ctx,SYM(D3D_ResourceDestroy),{buffer});
}
// D3DDevice_SetVertexShaderInput(handle, count, inputs), as the original orders its device writes.
uint32_t SetNativeVertexInput(X86Context& ctx,uint32_t handle,uint32_t count,uint32_t inputs){
    XDK_REQUIRE("native direct vertex inputs",XDK_KEY(CDevice_VertexInputHandle),XDK_KEY(CDevice_VertexInputCount),
                XDK_KEY(CDevice_VertexInputs),XDK_KEY(CDevice_Time),XDK_DATA(D3D_ResourceDestroy));
    RequireNativeShaderSelection();
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    auto release=[&]{
        for(uint32_t i=0;i<Dev(XDK_CDevice_VertexInputCount);++i)
            ReleaseDirectInput(ctx,Dev(XDK_CDevice_VertexInputs+i*sizeof(xdk::DirectStreamInput5849)));
    };
    if(!handle){
        W32(kDirtyFlags,(R32(kDirtyFlags)&~xdk::kDirectInputsDirty5849)|0x70);
        release();SetDev(XDK_CDevice_VertexInputCount,0);EndDirectInputs();return 0;
    }
    if(count>xdk::kDirectInputStreams5849)throw std::out_of_range("Direct vertex inputs exceed the device's 16 streams");
    auto declaration=ResolveNativeVertexDeclaration(handle);
    std::array<xdk::DirectStreamInput5849,xdk::kDirectInputStreams5849> streams{};
    {
        mem::BackingLease lease;
        if(count&&!lease.Contains(inputs,count*sizeof(xdk::DirectStreamInput5849)))throw std::invalid_argument("Unmapped direct vertex inputs");
        std::memcpy(streams.data(),HostPtr(inputs),count*sizeof(xdk::DirectStreamInput5849));
    }
    for(uint32_t i=0;i<count;++i)if(!streams[i].buffer)throw std::invalid_argument("Direct vertex input without a buffer");
    for(const auto& row:declaration->inputs)
        if(row.stream>=0&&uint32_t(row.stream)>=count)throw std::invalid_argument("Direct vertex input row reads a stream that was not given");
    for(uint32_t i=0;i<count;++i)W32(streams[i].buffer,R32(streams[i].buffer)+0x80000);
    release();
    W32(kDirtyFlags,(R32(kDirtyFlags)&~0x70u)|xdk::kDirectInputsDirty5849);
    SetDev(XDK_CDevice_VertexInputHandle,handle);SetDev(XDK_CDevice_VertexInputCount,count);
    std::memcpy(HostPtr(kDevice+XDK_CDevice_VertexInputs),streams.data(),count*sizeof(xdk::DirectStreamInput5849));
    if(!g_direct_inputs.active){g_direct_inputs.regular=g_state.streams;g_direct_inputs.active=true;}
    g_direct_inputs.declaration=std::move(declaration);
    for(uint32_t i=0;i<16;++i)Set(g_state.streams[i],i<count?DirectStream(streams[i]):gpu::State::Stream{});
    Set(g_state.base_vertex,0u);g_inline_vertex_inputs.Reset();
    return 0;
}
HLE_STDCALL(D3DDevice_SetVertexShaderInput, 3) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    return SetNativeVertexInput(ctx,a[0],a[1],a[2]);
}
#if HAS_D3DDevice_SetVertexShaderInputDirect && HAS_D3D_DirectVertexShader && HAS_D3DDevice_SelectVertexShaderDirect
// D3DDevice_SetVertexShaderInputDirect(rows, count, inputs): the rows go into the direct record, then
// SetVertexShaderInput with its handle.
HLE_STDCALL(D3DDevice_SetVertexShaderInputDirect, 3) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if(!a[0])return SetNativeVertexInput(ctx,0,a[1],a[2]);
    const uint32_t record=DirectVertexRecord();
    CopyDirectRows(record,a[0]);
    return SetNativeVertexInput(ctx,record|1u,a[1],a[2]);
}
#endif
#endif
// A draw with direct inputs in force: the hardware takes the attribute formats from the handle SetVertexShaderInput
// was given and the program from the selected shader. When their rows differ, the draw uses the selected program
// with those rows' layout (Call of Duty 3 sets inputs with one record and draws with programs selected after it).
void RequireDirectInputDeclaration(){
    if(!g_direct_inputs.active)return;
    const auto& selected=g_state.vs;const auto& rows=g_direct_inputs.declaration;
    if(!selected||!rows)throw std::logic_error("Direct vertex inputs without a declaration");
    if(selected.get()==rows.get()||selected==g_direct_inputs.combined)return;
    bool same=true;
    for(unsigned reg=0;reg<16&&same;++reg){
        const auto&x=selected->inputs[reg],&y=rows->inputs[reg];
        same=x.stream==y.stream&&(x.stream<0||(x.offset==y.offset&&x.type==y.type));
    }
    if(same)return;
    if(!rows->native_layout)throw std::invalid_argument("Direct vertex inputs have no native layout");
    // Titles switch programs at every draw: keep the pairs (bounded), checked against reused addresses.
    struct Pair{std::weak_ptr<gpu::VertexShader> selected,rows;std::shared_ptr<gpu::VertexShader> combined;};
    static std::vector<Pair> pairs;
    std::shared_ptr<gpu::VertexShader> combined;
    for(const auto& pair:pairs)
        if(pair.selected.lock()==selected&&pair.rows.lock()==rows){combined=pair.combined;break;}
    if(!combined){
        combined=std::make_shared<gpu::VertexShader>(*selected);
        combined->native_layout=rows->native_layout;
        combined->inputs=rows->inputs;
        combined->stream_stride=rows->stream_stride;
        if(pairs.size()>=64)pairs.erase(pairs.begin());
        pairs.push_back({selected,rows,combined});
    }
    g_direct_inputs.selected=selected;
    g_direct_inputs.combined=combined;
    Set(g_state.vs,std::move(combined));
}
// Automatically recognized XDK library producer. All callers use native
// constants/semantic storage;no system-program GPU packets are generated.
#if HAS_D3D_FvfSystemProgram
HLE_FASTCALL(D3D_FvfSystemProgram, 0) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);RequireNativeShaderSelection();
    if(a[0]!=kDevice)throw std::invalid_argument("Native fixed producer received an unknown device");
    const auto shader=Dev(XDK_CDevice_VertexShader);
    if(!shader)throw std::invalid_argument("Native fixed producer has no shader record");
    const auto flags=R32(shader+4);if(!(flags&2))return shader;
    Walk(Dev(kDevPush));RefreshNativeFvfSystem(ctx.fcw);
    return Dev(kDevPush);
}
#endif

#if HAS_TEMP_D3DDeferredFogState
HLE_STDCALL(TEMP_D3DDeferredFogState,1){
    std::lock_guard<temp_recomp::GuestRecursiveMutex>lock(g_lock);
    if(a[0]!=kDevice)throw std::invalid_argument("Native fog received an unknown device");
    Walk(Dev(kDevPush));PublishNativeDeferredFog(ctx);return Dev(kDevPush);
}
#endif
#if TEMP_LATER_SOURCE_DEVICE
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetShaderConstantMode));
#endif
HLE_STDCALL(D3DDevice_SetShaderConstantMode, 1) {
#if TEMP_LATER_SOURCE_DEVICE
    return InvokeDeviceCpu3925(ctx,GUEST_ORIG(D3DDevice_SetShaderConstantMode),SOURCE_STACK_ARGS(D3DDevice_SetShaderConstantMode,1),[&]{CaptureDeviceCpu3925();});
#endif
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    XDK_REQUIRE("native constant mode",XDK_KEY(VertexShader_RecordVersion),XDK_KEY(CDevice_Size),XDK_KEY(CDevice_Flags),XDK_DATA(D3D_DirtyFlags));
    if(XDK_VertexShader_RecordVersion!=5849)throw std::invalid_argument("Unsupported native constant-mode layout");
    // The recognized library routine supplies its relocated field/table metadata.
    // Copy immutable defaults before the drain, releasing source leases first.
    const auto source=[&] {
        mem::BackingLease lease;const uint32_t entry=SYM(D3DDevice_SetShaderConstantMode);
        if(!lease.Contains(entry,0x70))throw std::invalid_argument("Unmapped native constant-mode routine");
        xdk::ConstantModeSource result;
        const auto*code=static_cast<const uint8_t*>(HostPtr(entry));const uint32_t bytes=xdk::ConstantModeRoutineBytes5849({code,0x70});
        if(!lease.Contains(entry,bytes))throw std::invalid_argument("Unmapped native constant-mode routine");
        result.metadata=xdk::ReadConstantMode5849({code,bytes},XDK_CDevice_Size,XDK_CDevice_Flags);
        if(!(a[0]&~0x10u)){
            if(!lease.Contains(result.metadata.defaults_address,48))throw std::invalid_argument("Unmapped native constant-mode defaults");
            std::memcpy(result.defaults.data(),HostPtr(result.metadata.defaults_address),48);
        }
        return result;
    }();
    Walk(Dev(kDevPush)); // Pending inline values/draws precede this direct state change.
    const auto update=xdk::PlanConstantMode(a[0],Dev(XDK_CDevice_Flags),R32(kDirtyFlags));
    SetDev(XDK_CDevice_Flags,update.flags);SetDev(source.metadata.mode_offset,update.mode);
    if(update.reset_defaults){
        W32(kDirtyFlags,update.dirty);
        for(unsigned i=0;i<3;++i){std::array<float,4>value;std::memcpy(value.data(),source.defaults[i].data(),16);Set(g_state.vsc[60+i],value);}
    }
    g_own_constants=update.owns_reserved;
    UpdateViewportConstants();
    return 0;
}

void RequireNativePixelShaderLayout(){
    XDK_REQUIRE("native pixel shader",XDK_KEY(VertexShader_RecordVersion),XDK_KEY(CDevice_Size),XDK_KEY(CDevice_PixelShader),XDK_KEY(CDevice_Flags),XDK_KEY(PixelShader_Definition));
    xdk::RequirePixelShaderLayout5849(XDK_VertexShader_RecordVersion,XDK_CDevice_Size,XDK_CDevice_PixelShader,XDK_CDevice_Flags,XDK_PixelShader_Definition);
}
xdk::PixelShaderRelease5849 NativePixelShaderRelease(){
    static const auto allocator=[] {
        RequireNativePixelShaderLayout();
        mem::BackingLease lease;const uint32_t entry=SYM(D3DDevice_DeletePixelShader);
        if(!lease.Contains(entry,0x1d))throw std::invalid_argument("Unmapped native pixel-shader release routine");
        const auto source=xdk::ReadPixelShaderRelease5849({static_cast<const uint8_t*>(HostPtr(entry)),0x1d},entry);
        if(!lease.Contains(source.function,1))throw std::invalid_argument("Unmapped native pixel-shader allocator");
        return source;
    }();
    return allocator;
}
HLE_STDCALL(D3DDevice_CreatePixelShader, 2) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNativePixelShaderLayout();
    auto ps = std::make_shared<gpu::PixelShader>();
    std::memcpy(ps->def, HostPtr(a[0]), sizeof(ps->def));
    ps->native_combiner=gpu::CreateNativePixelCombiner(xdk::DecodePixelCombiner(ps->def));
    uint32_t rec = mem::AllocSystem(xdk::kPixelShaderRecordBytes5849, 16);
    if(!rec)return 0x8007000e;
    W32(rec,1);W32(rec+4,1);W32(rec+8,rec+12);
    std::memcpy(HostPtr(rec+12),ps->def,sizeof(ps->def));
    ps->handle = rec;
    g_ps[rec] = ps;
    W32(a[1], rec);
    return 0;
}

HLE_STDCALL(D3DDevice_DeletePixelShader, 1) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNativePixelShaderLayout();
    auto it=g_ps.find(a[0]);const bool native=it!=g_ps.end();
    const uint32_t references=R32(a[0])-1;
    const bool release=!references&&R32(a[0]+4);
    xdk::PixelShaderRelease5849 allocator;
    // Library-created records belong to its CPU heap, not the host system pool.
    // Resolve/validate the original allocator before changing any ownership.
    if(release&&!native)allocator=NativePixelShaderRelease();
    W32(a[0],references);
    if(!references){
        g_inline_ps.Erase(a[0]);if(native)g_ps.erase(it);
        if(release){
            if(native)mem::FreeSystem(a[0]);
            else CallGuest(ctx,allocator.function,{a[0],allocator.tag});
        }
    }
    return 0;
}

HLE_STDCALL(D3DDevice_SetPixelShader, 1) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNativePixelShaderLayout();
    // Pending draws retain the pixel program and constants from their call.
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    std::shared_ptr<gpu::PixelShader> selected;
    auto it = g_ps.find(a[0]);
    if (!a[0]) {
        // Null switches to native fixed processing;the other CPU shadows remain.
    } else if (it != g_ps.end()) {
        selected=it->second;
    } else if (XDK_PixelShader_Definition != xdk::kUnknown) {
        // made by library code the title inlined: the object points at its definition, handles are reused
        const void* def = HostPtr(R32(a[0] + XDK_PixelShader_Definition));
        selected = g_inline_ps.Get(a[0],
            [&](const gpu::PixelShader& cached){return !std::memcmp(cached.def,def,sizeof(cached.def));},
            [&]{
                auto next=std::make_shared<gpu::PixelShader>();next->handle=a[0];
                std::memcpy(next->def,def,sizeof(next->def));
                next->native_combiner=gpu::CreateNativePixelCombiner(xdk::DecodePixelCombiner(next->def));
                return next;
            });
    } else throw std::invalid_argument("Unknown native pixel shader handle;source fallback is unavailable");
    const uint32_t slot=XDK_CDevice_PixelShader;
    const auto shadow=xdk::PlanPixelShaderSelection5849(a[0],Dev(slot+4),Dev(slot+8),Dev(slot+12),R32(kDirtyFlags),
        selected?std::span<const uint32_t>(selected->def):std::span<const uint32_t>{});
    SetDev(slot,shadow.handle);W32(kDirtyFlags,shadow.dirty);
    if(shadow.definition_written){SetDev(slot+4,shadow.final_inputs);SetDev(slot+8,shadow.constant_flags);SetDev(slot+12,shadow.texture_modes);}
    g_inline_pixel_program.Reset();
    Set(g_state.ps,selected);
    // The library's null selection calls SetRenderState_TextureFactor with the stored factor, which puts it back
    // into all sixteen combiner colours: fixed-function draws after a pixel shader read TFACTOR, not that
    // shader's constants.
    if(!selected){SetComplex(gpu::kRsTextureFactor,R32(kRenderState+gpu::kRsTextureFactor*4));return 0;}
    const uint32_t* d = selected->def;
    const bool cpu_shadow=!(Dev(XDK_CDevice_Flags)&0x10);
    if(cpu_shadow)std::memcpy(HostPtr(kRenderState),d,57*4);
    // Publish named native colour inputs directly, with one dirty-range mark.
    // Definition storage belongs to the retained shader, separate from State.
    auto& colors = const_cast<gpu::DrawControls::CombinerColors&>(g_state.controls.combiner);
    std::copy_n(d + 10, 8, colors.c0.begin());
    std::copy_n(d + 18, 8, colors.c1.begin());
    colors.final0 = d[43];
    colors.final1 = d[44];
    g_state.Mark(&colors, sizeof(colors));

    // Preserve source readback bookkeeping without method-to-native lookups.
    auto mirror = [&](uint32_t method, const uint32_t* words) {
        std::copy_n(words, 8, g_compat_simple.begin() + (method >> 2));
    };
    mirror(xdk::simple::kMPsAlphaInputs, d);
    mirror(xdk::simple::kMPsConstant0, d + 10);
    mirror(xdk::simple::kMPsConstant1, d + 18);
    mirror(xdk::simple::kMPsAlphaOutputs, d + 26);
    mirror(xdk::simple::kMPsRgbInputs, d + 34);
    mirror(xdk::simple::kMPsRgbOutputs, d + 45);
    auto put = [](uint32_t method, uint32_t value) { g_compat_simple[method >> 2] = value; };
    put(xdk::simple::kMPsFinalAbcd, d[8]);
    put(xdk::simple::kMPsFinalEfgh, d[9]);
    put(xdk::simple::kMPsCompareMode, d[42]);
    put(xdk::simple::kMPsFinalConstant0, d[43]);
    put(xdk::simple::kMPsFinalConstant1, d[44]);
    put(xdk::simple::kMPsCombinerCount, d[53]);
    put(0x1e70,d[54]);
    put(xdk::simple::kMPsDotMapping, d[55]);
    put(xdk::simple::kMPsInputTexture, d[56]);
    Set(g_state.pixel_texture,xdk::DecodePixelTextureModes(d[54]));
    Set(g_state.rs[gpu::kRsPsTextureModes],d[54]);
    if(cpu_shadow)W32(kRenderState+gpu::kRsPsTextureModes*4,d[54]);
    return 0;
}

uint32_t NativePixelConstantCacheOffset(){
    static const uint32_t offset=[] {
        RequireNativePixelShaderLayout();
        mem::BackingLease lease;const uint32_t entry=SYM(D3DDevice_SetPixelShaderConstant);
        if(!lease.Contains(entry,0x93))throw std::invalid_argument("Unmapped native pixel-constant routine");
        const auto metadata=xdk::ReadPixelConstantMetadata5849({static_cast<const uint8_t*>(HostPtr(entry)),0x93},XDK_CDevice_Size);
        constexpr uint32_t expected[]={0x3f800000,0,0x437f0000};
        for(unsigned i=0;i<3;++i){
            if(!lease.Contains(metadata.tables[i],16))throw std::invalid_argument("Unmapped native pixel-constant table");
            for(unsigned lane=0;lane<4;++lane)if(R32(metadata.tables[i]+lane*4)!=expected[i])throw std::invalid_argument("Unsupported native pixel-constant arithmetic table");
        }
        return metadata.cache_offset;
    }();
    return offset;
}
HLE_STDCALL(D3DDevice_SetPixelShaderConstant, 3) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    const uint32_t first=a[0],src=a[1],count=a[2];
    if(!count)return 0;
    // The library takes registers 0 to 15: it matches each against the shader's 4-bit mappings and caches
    // it. Mappings are 0 to 7 or 0xF (keep the literal), so 8 to 14 only reach the cache (Midnight Club 3
    // sets nine from 0). Register 15 would replace literals, which this does not do: it stops here.
    if(first>=15||count>15-first)throw std::invalid_argument("Invalid native pixel constant range");
    RequireNativePixelShaderLayout();
    if(!g_state.ps||!g_state.ps->native_combiner)throw std::invalid_argument("Native pixel constants require a selected native pixel program");
    // Immutable recognized library metadata is checked once, without retained source pointers.
    const uint32_t cache=NativePixelConstantCacheOffset();
    const uint32_t pending=Dev(kDevPush);if(pending!=g_walk)Walk(pending);
    auto&colors=const_cast<gpu::DrawControls::CombinerColors&>(g_state.controls.combiner);
    const auto bindings=g_inline_pixel_program.ConstantBindings(g_state);
    uint32_t changed=0;
    for(uint32_t i=0;i<count;++i){
        const uint32_t reg=first+i;
        Load(g_state.psc[reg],src+i*16);
        std::array<uint32_t,4>bits;std::memcpy(bits.data(),g_state.psc[reg].data(),16);
        const uint32_t packed=xdk::PackPixelConstant5849(bits);
        SetDev(cache+reg*4,packed);
        const auto mask=gpu::ApplyPackedPixelConstantColors(colors,bindings,reg,{&packed,1});changed|=mask;
        // These original CPU readbacks are updated even when shader bind mirroring is suppressed.
        for(unsigned lane=0;lane<8;++lane){
            if(mask&(1u<<lane)){W32(kRenderState+(10+lane)*4,packed);g_compat_simple[(xdk::simple::kMPsConstant0>>2)+lane]=packed;}
            if(mask&(1u<<(8+lane))){W32(kRenderState+(18+lane)*4,packed);g_compat_simple[(xdk::simple::kMPsConstant1>>2)+lane]=packed;}
        }
        if(mask&(1u<<16)){W32(kRenderState+43*4,packed);g_compat_simple[xdk::simple::kMPsFinalConstant0>>2]=packed;}
        if(mask&(1u<<17)){W32(kRenderState+44*4,packed);g_compat_simple[xdk::simple::kMPsFinalConstant1>>2]=packed;}
    }
    if(changed)g_state.Mark(&colors,sizeof(colors));
    return 0;
}

// Source flags 0/1 distinguish callback ordering; both use full native GPU
// completion for this conservative baseline. Do not substitute submission-only
// acknowledgement. Async scheduling and arbitrary CPU-image readers need more work.
#if HAS_D3DDevice_InsertCallback
HLE_STDCALL(D3DDevice_InsertCallback, 3) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    RequireNoNativePushRecording("InsertCallback");
    if (callback_service::Enabled()) {
        if(native_callback::Enabled())throw std::runtime_error("Native semaphore callbacks require synchronous completion mode");
        if (a[0]>1 || !a[1] || !g_backend || !g_backend->AsyncCompletionMarkers() || !g_backend->SupportsCompletionBoundaries())
            x86_trap(ctx, SYM(D3DDevice_InsertCallback), "asynchronous native GPU callback contract rejected");
        Walk(Dev(kDevPush));
        SyncDeferred();
        callback_service::Insert(*g_backend,a[0],a[1],a[2]);
        return 0;
    }
    const bool completed = gpu::CompleteCallback(a[0], a[1], a[2], [&] {
        if (!g_backend) return false;
        Walk(Dev(kDevPush));
        SyncDeferred();
        if (diag::Perf()) LOG_FIRST(16, "native GPU flush caller: callback return %08X flags %u function %08X context %08X", R32(ctx.esp), a[0], a[1], a[2]);
        CompleteNativeGpuWork("synchronous API callback");
        return true;
    }, [&](uint32_t function, uint32_t context) {
#if TEMP_NATIVE_DEVICE_RELEASE_5849
        NativeDeviceCallbackScope callback_scope;
#endif
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        auto callback_receipt=g_backend->BeginSynchronousCallbackCapture(a[0],function,context);
#endif
        if(native_callback::Enabled()) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(callback_receipt)throw std::runtime_error("Native callbacks cannot replace source callback capture");
#endif
            native_callback::Invoke(ctx,function,context);
        } else CallGuest(ctx, function, {context});
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(callback_receipt)callback_receipt->Returned();
#endif
    });
    if (!completed) x86_trap(ctx, SYM(D3DDevice_InsertCallback), "native GPU callback rejected before completion");
    return 0;
}
#endif

// drawing

HLE_STDCALL(D3DDevice_DrawVertices, 3) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    HleScope hle;
    Walk(Dev(kDevPush));CommitRequestedFog(ctx);  // constants/attributes pushed inline since the last drain apply to this draw
    SyncDeferred();RequireDirectInputDeclaration();
    if (g_push_recording) { g_push_recording->Draw(a[0], a[1], a[2], nullptr); return 0; }
    if (g_backend) {if(a[2])g_indexed_carryover.Invalidate();g_backend->Draw(g_state, a[0], a[1], a[2], nullptr);}
    return 0;
}

HLE_STDCALL(D3DDevice_DrawIndexedVertices, 3) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    HleScope hle;
    Walk(Dev(kDevPush));CommitRequestedFog(ctx);  // constants/attributes pushed inline since the last drain apply to this draw
    SyncDeferred();RequireDirectInputDeclaration();
    const uint8_t* indices = a[2] ? static_cast<const uint8_t*>(HostPtr(a[2])) : nullptr;
    if (g_push_recording) { g_push_recording->Draw(a[0], 0, a[1], indices); return 0; }
    if (g_backend) {if(a[1])g_indexed_carryover.Invalidate();g_backend->Draw(g_state, a[0], 0, a[1], indices);}
    return 0;
}

// DrawVerticesUP(prim, count, vertices, stride): the vertices are copied to a ring the render thread reads, stream 0
// points there through a vertex buffer header for the draw. A half of the ring is written again once the draws
// that read it are done.
namespace {
constexpr uint32_t kUpRing = 4u << 20, kUpHalf = kUpRing / 2;
uint32_t g_up_ring = 0, g_up_pos = 0, g_up_header = 0, g_up_fence[2] = {};

uint32_t UpVertices(const void* src, uint32_t bytes) {
    if (!g_up_ring) {
        g_up_ring = mem::AllocContiguous(kUpRing, 0, 0xFFFFFFFF, 0x1000);
        g_up_header = mem::AllocSystem(20);
        std::memset(HostPtr(g_up_header), 0, 20);
        W32(g_up_header, 1);  // a vertex buffer, one reference
    }
    bytes = std::min(bytes, kUpHalf);
    uint32_t room = (bytes + 63) & ~63u;
    uint32_t pos = g_up_pos + room > kUpRing ? 0 : g_up_pos;
    uint32_t from = g_up_pos ? (g_up_pos - 1) / kUpHalf : 1, to = (pos + room - 1) / kUpHalf;
    if (to != from) {
        g_up_fence[from] = g_backend->Fence();
        g_backend->WaitFence(g_up_fence[to]);
    }
    std::memcpy(HostPtr(g_up_ring + pos), src, bytes);
    g_up_pos = pos + room;
    W32(g_up_header + 4, mem::PhysicalFromVirtual(g_up_ring + pos));
    return g_up_header;
}

bool TryNativeDrawUp(uint32_t prim, uint32_t count, const void* vertices, uint32_t stride) {
    if (!g_backend->SupportsHostVertices()) return false;
    uint64_t bytes = uint64_t(count) * stride;
    if (!vertices || bytes > UINT32_MAX) throw std::invalid_argument("Invalid native UP vertex span");
    if(count)g_indexed_carryover.Invalidate();
    const gpu::VertexBuffer input{static_cast<const uint8_t*>(vertices),uint32_t(bytes),stride};
    if(g_inline_textures.HasOverrides())try{
        xdk::DrawInlineUserVertices(temp_recomp::XboxVertexBytes,*g_backend,g_state,prim,count,input,[&](gpu::State& snapshot,uint8_t sampled){
            mem::BackingLease lease;
            return g_inline_textures.Capture<false>(snapshot,g_compat_simple,mem::kPhysicalSize,
                [](uint32_t at){return mem::VirtualFromPhysical(at);},
                [&](uint32_t at,uint32_t size){RequireNativeReturnData(at,size);return lease.Contains(at,size);},
                [](uint32_t at){return HostPtr(at);},sampled);
        });
    }catch(const std::exception& error){
        LOGR("native inline user draw rejected: %s primitive %u count %u stride %u texture0 %08X %08X %08X %08X %08X %08X %08X",error.what(),prim,count,stride,
            g_compat_simple[0x1b00/4],g_compat_simple[0x1b04/4],g_compat_simple[0x1b08/4],g_compat_simple[0x1b0c/4],g_compat_simple[0x1b10/4],g_compat_simple[0x1b14/4],g_compat_simple[0x1b1c/4]);throw;
    }else g_backend->DrawHostVertices(g_state,prim,count,input);
    return true;
}

void DrawPreparedUp(uint32_t prim, uint32_t count, const void* vertices, uint32_t stride) {
    if (g_push_recording) { g_push_recording->UserVertices(prim, count, vertices, stride); return; }
    if (TryNativeDrawUp(prim, count, vertices, stride)) return;
    auto stream = g_state.streams[0];
    Set(g_state.streams[0], {UpVertices(vertices, count * stride), stride});
    g_indexed_carryover.Invalidate();
    g_backend->Draw(g_state, prim, 0, count, nullptr);
    Set(g_state.streams[0], stream);
}

void DrawUp(uint32_t prim, uint32_t count, const void* vertices, uint32_t stride, bool drain_pending = true) {
    if (!g_backend || !count || !stride) return;
    if (drain_pending) Walk(Dev(kDevPush));
    SyncDeferred();
    DrawPreparedUp(prim, count, vertices, stride);
}

// bytes per vertex of the bound format: stream 0 of the FVF or of the shader's declaration
uint32_t VertexBytes() {
    if(gpu::HasNativeVertexLayout(g_state))return g_state.vs->native_layout->Description().stream_stride[0];
    if (gpu::UsesVertexLayout(g_state)) return g_state.vs ? g_state.vs->stream_stride[0] : 0;
    if(xdk::NativeFvfLayoutsEnabled())return xdk::FvfVertexLayout(g_state.vs_handle).stream_stride[0];
    gpu::VertexShader fvf;
    gpu::FvfInputs(g_state.vs_handle, fvf);
    return fvf.stream_stride[0];
}

uint32_t g_push_begin = 0;
}  // namespace

// Begin/End immediate mode. Titles inline Begin and the vertex data calls, so their commands are read from the scratch buffer.
namespace d3d {
namespace {
xdk::InlineVertexBatch g_inline_batch;
xdk::InlineIndexBatch g_inline_indices;
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
temp_recomp::IndexedCommandTracker g_inline_indexed_command;
#endif
uint32_t g_im_prim = 0, g_im_mask = 0;  // open primitive, slots it wrote
float g_im_attr[64];                    // 16 slots of x y z w
std::vector<float> g_im_vertices;       // full rows,or compact rows for an admitted native scope
temp_recomp::PrimitiveRegisterCapture g_im_capture; // no payload owner
// Live comparison is opt-in; ordinary selection stays reference.
std::vector<float> g_im_packed;
temp_recomp::DynamicImmediateRows g_dynamic_rows;
bool g_dynamic_rows_requested=false,g_dynamic_rows_active=false;
uint64_t g_dynamic_rows_draws=0,g_dynamic_rows_peak=0;
std::unique_ptr<temp_recomp::InlineConstantControl> g_dynamic_rows_control;
void AppendImmediateVertex(){
    if(g_dynamic_rows_active)g_dynamic_rows.Append(g_im_attr,uint16_t(g_im_mask),g_im_vertices);
    else g_im_vertices.insert(g_im_vertices.end(),g_im_attr,g_im_attr+64);
}
void BeginImmediateRows(){
    g_dynamic_rows_active=g_dynamic_rows_requested;
    if(g_dynamic_rows_active)g_dynamic_rows.Begin(std::span<const float,64>(g_im_attr),g_im_vertices);
    else g_im_vertices.clear();
}
uint32_t ImmediateRowsCount(const temp_recomp::PrimitiveRegisterCapture&capture){
    return g_dynamic_rows_active?g_dynamic_rows.Count():capture.Count(g_im_vertices);
}
void ObserveImmediateRows(){
    if(!g_dynamic_rows_control)return;
    ++g_dynamic_rows_draws;
    g_dynamic_rows_peak=std::max(g_dynamic_rows_peak,uint64_t(g_im_vertices.capacity()+g_im_packed.capacity())*4);
}


// draws the open primitive: the slots it wrote are FLOAT4 inputs of the bound program, or of the fixed pipeline
void EndPrimitive() {
    // Selected/queued owners survive cache retirement during submission.
    auto& packed=g_im_packed;
    const auto captured=g_im_capture;g_im_capture.Reset();
    if(g_dynamic_rows_active)g_dynamic_rows.Finish(uint16_t(g_im_mask),g_im_vertices);
    const uint32_t prim = g_im_prim, count = ImmediateRowsCount(captured);
    g_im_prim = 0;
    if (!prim || !count) return;
    g_indexed_carryover.Invalidate();
    // The older CPU snapshot refreshes the title's array declaration. Do it
    // before binding the float register rows assembled by the immediate draw.
    SyncDeferred();
    const auto handle = g_state.vs_handle;
    const bool pretransformed = !(handle & 1) && (handle & 0xE) == 4;
    auto bound = g_state.vs;
    // Fixed screen-space selection may also own a native system program.
    auto from = ((handle & 1) || (bound && bound->native_program)) ? bound : nullptr;
    const bool native_layout=g_backend && g_backend->SupportsHostVertexLayouts();
    if(!native_layout)throw std::logic_error("Native immediate draw requires native vertex layouts");
    auto view = g_immediate_shader_views.Get(from,g_im_mask,captured.StoredMask(),pretransformed,[&] {
        // Publish only a complete immutable object; allocation failures may retry.
        auto shader = std::make_shared<gpu::VertexShader>();
        if (from) {
            shader->program = from->program;
            shader->native_program = from->native_program;
            shader->program_type = from->program_type;
        }
        static const bool reuse_layout = [] {
            const char* value = std::getenv("TEMP_RECOMP_IMMEDIATE_LAYOUT_REUSE");
            return value && std::strcmp(value, "1") == 0;
        }();
        auto [layout, created] = g_immediate_shader_views.NativeLayout(uint16_t(g_im_mask), captured,
                                                                     pretransformed, reuse_layout);
        shader->native_layout = std::move(layout);
        if (created && diag::Perf())
            temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::ImmediateNativeLayouts);
        return shader;
    },[&]{return !from||!from->handle||g_vs.contains(from->handle);});
    struct RestoreBinding {
        std::shared_ptr<gpu::VertexShader> layout;
        uint32_t handle;
        ~RestoreBinding() { Set(g_state.vs, layout); Set(g_state.vs_handle, handle); }
    } restore{bound, handle};
    Set(g_state.vs, view);
    Set(g_state.vs_handle, handle | 1);
    if(g_dynamic_rows_active){
        ObserveImmediateRows();
        DrawPreparedUp(prim,count,g_im_vertices.data(),g_dynamic_rows.Words()*4);
        return;
    }
    if(captured.Active()){
        DrawPreparedUp(prim,count,g_im_vertices.data(),captured.RowWords()*4);
        return;
    }
    if(native_layout&&g_im_mask&&!g_inline_textures.HasOverrides()&&!g_push_recording) {
        static const bool capture=[] {const char* v=std::getenv("TEMP_RECOMP_NATIVE_REGISTER_CAPTURE");return v&&std::strcmp(v,"1")==0;}();
        if(capture) {
            const bool captured=g_backend->TryDrawHostRegisters(g_state,prim,count,uint16_t(g_im_mask),g_im_vertices);
            if(captured){LOG_FIRST(1,"native register capture: direct packed queue storage");return;}
        }
    }
    temp_recomp::PackFloat4Registers(g_im_vertices, count, uint16_t(g_im_mask), packed);
    ObserveImmediateRows();
    const uint32_t stride = view->native_layout ? view->native_layout->Description().stream_stride[0] : view->stream_stride[0];
    DrawPreparedUp(prim, count, packed.data(), stride);
}

void TraceInlineBatch(uint32_t count){
        static const bool trace=[] {const char*value=std::getenv("TEMP_RECOMP_TRACE_COMMANDS");return value&&std::strcmp(value,"1")==0;}();
        if(trace&&!g_state.textures[0]){static std::array<std::array<uint32_t,9>,32>seen{};static size_t used=0;
            const std::array<uint32_t,9>key{g_state.textures[0],Dev(kDevTextures),uint32_t(g_state.images[0].identity),g_state.rs[gpu::kRsTextureFactor],R32(kRenderState+gpu::kRsTextureFactor*4),std::bit_cast<uint32_t>(g_im_attr[12]),std::bit_cast<uint32_t>(g_im_attr[13]),std::bit_cast<uint32_t>(g_im_attr[14]),std::bit_cast<uint32_t>(g_im_attr[15])};
            if(g_inline_batch.Stride()>=24&&used<seen.size()&&std::find(seen.begin(),seen.begin()+used,key)==seen.begin()+used){seen[used++]=key;
                LOGR("inline binding trace: native_texture %08X device_texture %08X native_image %08X shader %08X stride %u count %u",key[0],key[1],key[2],g_state.vs_handle,g_inline_batch.Stride(),count);
                LOGR("inline color trace: factor %08X source_factor %08X current_diffuse %08X %08X %08X %08X published_factor %.4f %.4f %.4f %.4f",key[3],key[4],key[5],key[6],key[7],key[8],g_state.fragment.texture_factor[0],g_state.fragment.texture_factor[1],g_state.fragment.texture_factor[2],g_state.fragment.texture_factor[3]);
                LOGR("inline device trace: pointer %08X expected %08X source_shader %08X selected %08X source_color0 %08X first_words %08X %08X %08X %08X %08X %08X",R32(kDevicePtr),kDevice,Dev(XDK_CDevice_VertexShaderHandle),g_state.vs_handle,g_state.controls.combiner.c0[0],static_cast<const uint32_t*>(g_inline_batch.Data())[0],static_cast<const uint32_t*>(g_inline_batch.Data())[1],static_cast<const uint32_t*>(g_inline_batch.Data())[2],static_cast<const uint32_t*>(g_inline_batch.Data())[3],static_cast<const uint32_t*>(g_inline_batch.Data())[4],static_cast<const uint32_t*>(g_inline_batch.Data())[5]);
            }
        }
}

// A target-state command has no callback or CPU result consumption. The
// opt-in path still drains local borrowed writes,then guards the exact target
// headers/backing before a native clear. Unrelated retained results stay owned.
bool PrepareNativeSurfaceBoundary(const char*reason){
    static const bool ordered=[] {const char*v=std::getenv("TEMP_RECOMP_ORDERED_SURFACE_BOUNDARIES");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_ORDERED_SURFACE_BOUNDARIES must be0or1");}();
    if(!ordered){DrainNativeReturns(reason);return false;}
    if(!NativeOwnedReturnsEnabled()||!g_backend||!g_backend->SupportsOwnedVisibilityResults()||!g_backend->SupportsRecordedGeometry())
        throw std::logic_error("Ordered surface boundaries require owned native results/geometry");
    DrainLocalNativeReturns(reason);return true;
}

struct InlineColorTargetHost {
    uint32_t offset;
    static gpu::TextureDesc DescribeRawColor(const gpu::Surface& current) {
        return xdk::NativeSurfaceSource::DescribeInlineColor(current);
    }
    static gpu::Surface CaptureRawColor(const gpu::TextureDesc& description) {
        return xdk::NativeSurfaceSource::CaptureInlineColor(description);
    }
    static bool ReadContainer(uint32_t at, gpu::TextureDesc& description) {
        return xdk::NativeImageSource::ReadContainer(at, description);
    }
    static uint32_t PhysicalAddress(uint32_t at) { return mem::PhysicalFromVirtual(at); }
    static uint32_t VirtualAddress(uint32_t at) { return mem::VirtualFromPhysical(at); }
    template<class Capture>
    static auto WithBacking(Capture&& capture) {
        mem::BackingLease lease;
        return capture([&](uint32_t at, uint32_t size) { return lease.Contains(at, size); });
    }
    void TraceContainer(const gpu::TextureDesc& d) const {
        static const bool trace=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_COMMANDS");return v&&std::strcmp(v,"1")==0;}();
        static unsigned traces=0;
        if(trace&&traces++<12)LOGR("inline target: header %08X old %08X new %08X format %X size %ux%u pitch %u linear %u depth %u levels %u cube %u dma_changed %u layout_changed %u primitive %u",g_state.rt.header,g_state.rt.data,offset,d.format,d.width,d.height,d.pitch,d.linear,d.depth,d.levels,d.cube,g_raw_color_dma_changed,g_raw_color_layout_changed,g_im_prim);
        if(trace&&traces<=12){
            gpu::TextureDesc depth;
            const bool described=g_state.zs.header&&xdk::NativeImageSource::ReadContainer(g_state.zs.header,depth);
            LOGR("inline depth: header %08X data %08X described %u format %X size %ux%u pitch %u linear %u depth %u levels %u cube %u",g_state.zs.header,g_state.zs.data,described,depth.format,depth.width,depth.height,depth.pitch,depth.linear,depth.depth,depth.levels,depth.cube);
        }
    }
};

void RetargetInlineColorOffset(uint32_t offset){
    InlineColorTargetHost host{offset};
    const auto next = xdk::CaptureRetargetedColor(g_state.rt, offset,
        {mem::kPhysicalSize, mem::kKernelDataSize, !g_raw_color_dma_changed && !g_raw_color_layout_changed,
         g_im_prim != 0}, host);
#if TEMP_NATIVE_DEVICE_RELEASE_5849
    ReclaimReleasedTitleBackings();
    TrackInlineTarget(next, false);
#endif
    Set(g_state.rt, next);
}

// A complete supported declaration replaces both targets atomically. Its CPU
// resource records remain untouched, just as with the original inline writer.
void ApplyInlineSurfacePair(const std::array<uint32_t,6>&words){
    const auto pair = [&] {
        mem::BackingLease lease;
        return xdk::CaptureInlineSurfacePair(words, mem::kPhysicalSize, mem::kKernelDataSize,
            g_raw_color_dma_changed, g_im_prim != 0,
            [](uint32_t at) { return mem::VirtualFromPhysical(at); },
            [&](uint32_t at, uint32_t bytes) { return lease.Contains(at, bytes); },
            [](const gpu::TextureDesc& target, bool depth) {
                return depth ? xdk::NativeSurfaceSource::CaptureInlineDepth(target) :
                               xdk::NativeSurfaceSource::CaptureInlineColor(target);
            });
    }();
#if TEMP_NATIVE_DEVICE_RELEASE_5849
    ReclaimReleasedTitleBackings();
    TrackInlineTarget(pair.depth, true);
    TrackInlineTarget(pair.color, false);
#endif
    xdk::PublishInlineSurfacePair(g_state_data, pair, words, g_compat_simple,
                                  g_inline_surface_clip, g_inline_window_clip);
    g_raw_color_layout_changed=false;
}

bool TryApplyInlineSurfacePair(uint32_t head, uint32_t payload, bool local_primitive) {
    return xdk::ConsumeInlineSurfacePair(head, payload, local_primitive, ReadNativeReturnData,
        [](uint32_t at) { return R32(at); }, PrepareNativeSurfaceBoundary, ApplyInlineSurfacePair);
}

// Recognize complete standard XDK READ/WRITE interrupt records, including
// inlined library producers. Targets come from the compiled dispatch table.
void SubmitInlineClear(uint32_t flags){
    RequireNoNativePushRecording("An inline clear");
    const bool ordered=PrepareNativeSurfaceBoundary("clear");
    if(g_im_prim)throw std::invalid_argument("Clear during an active primitive");
    auto request=g_inline_clear.Plan(g_state,g_compat_simple,flags);
    if(!request.flags)return;
    if(const auto samples=xdk::SampleClearRects(g_state,1,reinterpret_cast<const uint8_t*>(request.rectangle.data()));!samples.empty())
        request.rectangle=samples.front();
    if(!g_backend)throw std::logic_error("Inline clear has no native backend");
    if(!ordered){
        g_backend->Clear(g_state,1,reinterpret_cast<const uint8_t*>(request.rectangle.data()),
            request.flags,request.color,request.depth,request.stencil);return;
    }
    auto submit=[&]{
        // Clears consume targets/viewport only. Do not capture unrelated shader,
        // texture or vertex sources merely to submit a clear. This temporary
        // state is copied synchronously by the existing native queue.
        gpu::State clear;clear.rt=g_state.rt;clear.zs=g_state.zs;clear.viewport=g_state.viewport;
        {mem::BackingLease lease;
         for(auto*target:{&clear.rt,&clear.zs}){
            if(target->header){
                RequireNativeReturnData(target->header,20);
                gpu::Surface captured;
                if(!CaptureNativeReturnSurface(*target,captured))throw std::invalid_argument("Native return clear surface capture failed");
                *target=std::move(captured);
            }
            RequireNativeReturnHost(target->storage.image.bytes.data(),target->storage.image.bytes.size());
            RequireNativeReturnHost(target->storage.mirror_data,target->storage.mirror_bytes);
         }}
        // The temporary state is a separate publication. Every later producer,
        // including non-recorded immediate draws,must resync original fields.
        // Mark before submission so partial queue failure also leaves resync due.
        g_state.dirty.All();
        g_backend->Clear(clear,1,reinterpret_cast<const uint8_t*>(request.rectangle.data()),
            request.flags,request.color,request.depth,request.stencil);
    };
    try{submit();}catch(const NativeReturnDependency&){DrainNativeReturns("clear target dependency");submit();}
}

uint32_t TryInlineGpuCallback(uint32_t at,uint32_t end){
    if(end<at||end-at<20||R32(at)!=0x81d8c)return 0;
    std::array<uint32_t,7>words{};
    const uint32_t count=std::min<uint32_t>((end-at)/4,words.size());
    for(uint32_t i=0;i<count;++i)words[i]=R32(at+i*4);
    const auto record=xdk::ReadInlineCallback({words.data(),count});if(!record)return 0;
    auto*thread=kernel::Current();
    if(g_inline_callback_active||g_im_prim||!g_inline_batch.Empty()||!g_backend||!thread||!thread->ctx||
       !record->function||!dispatch::Find(record->function))
        throw std::invalid_argument("Unsupported inline GPU callback target/context");
    auto&ctx=kernel::CurrentContext();
    {mem::BackingLease lease;if(ctx.esp<8||!lease.Contains(ctx.esp-8,8))
        throw std::invalid_argument("Unmapped inline GPU callback stack");}
    const bool asynchronous=callback_service::Enabled();
    if(asynchronous&&(native_callback::Enabled()||!g_backend->AsyncCompletionMarkers()||
        !g_backend->SupportsCompletionBoundaries()||!g_backend->SupportsCompletionPresentation()))
        throw std::logic_error("Asynchronous inline callback requires native completion presentation support");
    // These two physical registers are also the callback mailbox. Retain their
    // writes without treating the interrupt record as a clear trigger.
    g_inline_clear.Write(g_compat_simple,0x1d8c,words[1]);
    g_inline_clear.Write(g_compat_simple,0x1d90,words[2]);
    if(asynchronous){
        // Preserve interrupted CPU/FP state while preparing and enqueueing.
        // The dispatcher invokes the original function only after real completion.
        xdk::InvokeInlineCallback(*record,ctx,g_inline_callback_active,[&]{SyncDeferred();},
            [&](uint32_t function,uint32_t context){callback_service::Insert(*g_backend,record->flags,function,context);});
        return record->words;
    }
    xdk::InvokeInlineCallback(*record,ctx,g_inline_callback_active,
        [&]{SyncDeferred();CompleteNativeGpuWork("inline callback");},
        [&](uint32_t function,uint32_t context){kernel::CallGuest(ctx,function,{context});});
    return record->words;
}

uint32_t TryInlineSourceFence(uint32_t at, uint32_t end) {
    struct SourceFencePacketHost {
        static uint32_t ReadWord(uint32_t address) { return R32(address); }
        static uint32_t ReadDevice(uint32_t offset) { return Dev(offset); }
        static uint32_t FenceControl() { return Dev(0x40); }
        static uint32_t SourceTime() { return Dev(XDK_CDevice_Time); }
        static uint32_t ReportAddress() { return g_source_report; }
        static auto Layout() {
            return xdk::SourceFenceLayout(XDK_VertexShader_RecordVersion, XDK_CDevice_Size,
                                          XDK_CDevice_Time, kDevPush, kDevThreshold, XDK_CDevice_FenceReport);
        }
        static bool PrimitiveActive() { return g_im_prim || !g_inline_batch.Empty(); }
        static const auto& Backend() { return g_backend; }
        static auto& Timeline() { return g_source_fences; }
        static auto& Visibility() { return g_visibility_reports; }
        static bool BatchedReturns() { return g_native_return_links && BatchedVisibilityCompletion(); }
        static bool OwnedReturns() { return NativeOwnedReturnsEnabled(); }
        static auto& Returns() { return *g_native_return_links; }
        static void ReadReturnData(uint32_t address, uint32_t bytes) { ReadNativeReturnData(address, bytes); }
        static void DrainReturns(const char* reason) { DrainNativeReturns(reason); }
        static void CompletePublication(const xdk::SourcePublicationDependency& dependency) {
            CompleteNativeSourcePublication(dependency);
        }
        static void PollFences() { PollNativeSourceFences(); }
        static void PublishPassed() { PublishNativeSourcePassed(); }
        static void Trace(uint32_t at, uint32_t end, uint32_t stamp, uint32_t time) {
            xdk::TraceSourceCommand("fence", at, end, stamp, time);
        }
        static void Dump() { xdk::DumpSourceCommands(); }
        static void ReportOrdinaryPublication() {
            if (!diag::Perf()) return;
            static bool reported = false;
            if (!reported) {
                LOGR("native source visibility publication prefix connected");
                reported = true;
            }
        }
        static void ReportBatchedPublication() {
            static bool reported = false;
            if (!reported && diag::Perf()) {
                LOGR("native ordered source-fence publication enabled");
                reported = true;
            }
        }
    };
    // 3925, 4134 and 5455 write a 6-word envelope, 5849 an 8-word one.
    constexpr unsigned words = XDK_SourceFence_PacketWords != xdk::kUnknown ? XDK_SourceFence_PacketWords
        : XDK_VertexShader_RecordVersion == 3925 || XDK_VertexShader_RecordVersion == 4134 ? 6 : 8;
    return temp_recomp::TrySubmitSourceFencePacket<words, SourceFencePacketHost>(at, end);
}

// Optional observation only: no query polls, publication, waits or state changes.
void TraceNativeReturnBoundary(uint32_t at,uint32_t end){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_RETURN_BOUNDARIES");return v&&!std::strcmp(v,"1");}();
    if(!enabled)return;
    struct Counts {
        uint64_t ends=0,pending=0,full=0,copies=0,reports=0,fences=0,older=0,eligible=0,packet_alias=0,target_alias=0;
        size_t min_older=128,max_older=0,max_words=0;
    };
    thread_local Counts c;
    thread_local auto since=std::chrono::steady_clock::now();
    ++c.ends;const size_t older=g_visibility_reports.Outstanding();c.older+=older;c.min_older=std::min(c.min_older,older);c.max_older=std::max(c.max_older,older);
    if(g_native_return_links&&g_native_return_links->Pending()){
        ++c.pending;const auto counts=g_native_return_links->TraceCounts();c.copies+=counts[0];c.reports+=counts[1];c.fences+=counts[2];
        const bool full=g_native_return_links->Full();c.full+=full;c.max_words=std::max(c.max_words,counts[0]+counts[1]+counts[2]);
        const bool packet_alias=g_native_return_links->Overlaps(at,12);c.packet_alias+=packet_alias;
        bool target_alias=false;
        if(!packet_alias&&end>=at&&end-at>=12){
            const auto physical=R32(at+8)&0xffffffu;
            if(physical)target_alias=g_native_return_links->Overlaps(mem::VirtualFromPhysical(physical),16);
        }
        c.target_alias+=target_alias;
        c.eligible+=counts[0]&&!counts[1]&&!counts[2]&&!older&&!full&&!packet_alias&&!target_alias;
    }
    const auto now=std::chrono::steady_clock::now();
    if(now-since>=std::chrono::seconds(1)){
        LOGR("native return boundary observation ends %llu pending %llu full %llu copies %llu reports %llu fences %llu older %llu min_older %zu max_older %zu max_words %zu eligible %llu packet_alias %llu target_alias %llu",
            (unsigned long long)c.ends,(unsigned long long)c.pending,(unsigned long long)c.full,(unsigned long long)c.copies,(unsigned long long)c.reports,(unsigned long long)c.fences,(unsigned long long)c.older,c.min_older,c.max_older,c.max_words,(unsigned long long)c.eligible,(unsigned long long)c.packet_alias,(unsigned long long)c.target_alias);
        c={};since=now;
    }
}
uint32_t TryInlineVisibilityReport(uint32_t at,uint32_t end,bool close_before_drain=false){
    if(end<at||end-at<12||(R32(at)!=0x817c8&&R32(at)!=0x817cc))return 0;
    bool batch=g_native_return_links&&BatchedVisibilityCompletion()&&g_native_return_links->Pending();
    bool close=close_before_drain&&g_native_return_links&&g_native_return_links->CopiesPending();
    if(batch||close||NativeOwnedReturnsEnabled())ReadNativeReturnData(at,12);
    const std::array<uint32_t,3>words={R32(at),R32(at+4),R32(at+8)};
    const auto packet=xdk::ReadVisibilityPacket(words);
    if(packet==xdk::VisibilityPacket::None)throw std::invalid_argument("Unsupported source visibility packet");
    if(!g_backend||g_im_prim||!g_inline_batch.Empty())throw std::invalid_argument("Unsupported source visibility context");
    uint32_t target=0;
    if(packet==xdk::VisibilityPacket::End){
        target=mem::VirtualFromPhysical(words[2]&0xffffffu);
        if(batch||close){
            if(g_native_return_links->Full())DrainNativeReturns("journal capacity");
        }
        if(batch||close||NativeOwnedReturnsEnabled())ReadNativeReturnData(target,16);
        mem::BackingLease lease;
        if(!(words[2]&0xffffffu)||!lease.Contains(target,16)||R32(target+12)!=0xffffffffu)
            throw std::invalid_argument("Invalid source visibility report storage");
    }
    SyncDeferred();
    // A dependency drain may have removed all return work. Preserve the original
    // asynchronous query contract when no ordered return publication remains.
    batch=batch&&g_native_return_links->Pending();
    const bool owned_close=close&&NativeOwnedReturnsEnabled()&&g_native_return_links->CopiesPending()&&!g_native_return_links->Full();
    close=close&&g_native_return_links->CopiesPending()&&!g_native_return_links->Full()&&g_visibility_reports.CanEndUnpublished(target);
    if(close_before_drain&&!close&&!batch&&!owned_close)DrainNativeReturns("visibility close dependency");
    if(packet==xdk::VisibilityPacket::Begin)g_visibility_reports.Begin(*g_backend,PublishNativeVisibilityReport);
    else if(owned_close)EndOwnedNativeReturnQuery(target);
    else if(close){
        TEMP_XBE_ZONE("Native query close before return drain");
        const auto report=g_visibility_reports.EndUnpublished(target,*g_backend);
        if(gpu::NativeVisibilityDeliveryEnabled())g_native_return_links->Drain("closed query return checkpoint",report);
        else DrainNativeReturns("query closed before return completion");
        // The original End polls here,after copies have been published. Keep
        // that order even when an older report aliases a copied source word.
        g_visibility_reports.Poll(*g_backend,PublishNativeVisibilityReport);
        LOG_FIRST(1,"native query close before return drain enabled");
    }
    else if(batch){
        mem::BackingMapToken mapping;
        {mem::BackingLease lease;mapping=lease.PhysicalMappingToken(target,16);if(!mapping)throw std::invalid_argument("Native visibility requires stable physical backing");}
        const auto report=g_visibility_reports.EndRetained(target,*g_backend);
        if(!report.value)throw std::invalid_argument("Invalid retained native visibility identity");
        g_native_return_links->AppendReport(target,mapping,report);
        static bool reported=false;if(!reported&&diag::Perf()){LOGR("native ordered visibility completion journal enabled");reported=true;}
    }else g_visibility_reports.End(target,*g_backend,PublishNativeVisibilityReport);
    return 3;
}

std::array<uint32_t,16>g_trace_vertex_formats{},g_trace_vertex_offsets{};
// Keep the rare large wide-index snapshot out of the packed packet frame.
// Wide inputs are validated against this immutable local copy before mutation.
template<size_t Capacity>
__declspec(noinline) void AppendWideInlineIndices(uint32_t source,uint32_t words){
    if(words>Capacity)throw std::length_error("Source index packet count exceeds hardware header");
    std::array<uint32_t,Capacity>values;
    {mem::BackingLease lease;if(!lease.Contains(source,words*4)){LOGR("wide index span rejected: source %08X words %u",source,words);throw std::invalid_argument("Unmapped source index packet");}
     for(unsigned i=0;i<words;++i)values[i]=R32(source+i*4);}
    g_inline_indices.Append({values.data(),words},true);
}
bool ArrayPacketStackEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_ARRAY_PACKET_STACK");
        if(!v||!std::strcmp(v,"1"))return true;if(!std::strcmp(v,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_ARRAY_PACKET_STACK must be 0 or 1");}();return enabled;
}
// One immutable bounded array-range snapshot. Preserve the source backing
// lease through AppendArrays,including all validation and index rebasing.
// The rare hardware-maximum packet uses a separate8KiB stack frame.
template<size_t Capacity>
__declspec(noinline) void AppendArrayInlineIndices(uint32_t source,uint32_t words){
    if(words>Capacity)throw std::length_error("Source index packet count exceeds hardware header");
    mem::BackingLease lease;if(!lease.Contains(source,words*4))throw std::invalid_argument("Unmapped source array packet");
    std::array<uint32_t,Capacity>ranges;
    for(uint32_t i=0;i<words;++i)ranges[i]=R32(source+i*4);
    g_inline_indices.AppendArrays({ranges.data(),words});
}
bool AppendInlineIndices(uint32_t head,uint32_t source,uint32_t words){
    const auto method=head&0x1ffc;if((head&0xe000)||(method!=0x1800&&method!=0x1808&&method!=0x1810))return false;
    // A zero-count method has no payload in either incrementing mode.
    // Preserve pending indices and avoid requiring a zero-byte backing span.
    if(!words&&(head==method||head==(method|0x40000000u)))return true;
    if((head!=((words<<18)|method)&&head!=((words<<18)|method|0x40000000u))||
       (!(head&0x40000000)&&words!=1)||!g_im_prim||!g_inline_batch.Empty()||!g_im_vertices.empty())
        throw std::invalid_argument("Unsupported/mixed inline index packet");
    if(words>2047)throw std::length_error("Source index packet count exceeds hardware header");
    if(method==0x1810){
        if(ArrayPacketStackEnabled()){
            if(words<=32)AppendArrayInlineIndices<32>(source,words);
            else AppendArrayInlineIndices<2047>(source,words);
        }else{
        mem::BackingLease lease;if(!lease.Contains(source,words*4))throw std::invalid_argument("Unmapped source array packet");
        std::vector<uint32_t>ranges(words);for(uint32_t i=0;i<words;++i)ranges[i]=R32(source+i*4);
        g_inline_indices.AppendArrays(ranges);
        }
    }else if(method==0x1800){
        mem::BackingLease lease;if(!lease.Contains(source,words*4)){LOGR("packed index span rejected: head %08X source %08X words %u",head,source,words);throw std::invalid_argument("Unmapped source index packet");}
        // No GPU service/wait runs here. Source backing remains pinned through
        // the complete copy into existing owned index storage.
        g_inline_indices.AppendPackedBytes({words?static_cast<const uint8_t*>(HostPtr(source)):nullptr,size_t(words)*4});
    }else if(words<=32)AppendWideInlineIndices<32>(source,words);
    else AppendWideInlineIndices<2047>(source,words);
    return true;
}

#if TEMP_RECOMP_OBSERVED_FENCE_3925
template<class Prepared>
static std::shared_ptr<const temp_recomp::GeometryRecord> TryPreparedIndexedDraw3925(
    const Prepared& prepared,mem::BackingLease& lease,
    temp_recomp::IndexedCommandExtent command,std::span<const uint16_t> indices,
    const gpu::PreparedIndexRange16& range,const xdk::InlineVertexInputs::Plan& plan,gpu::State& state){
    using Scope=temp_recomp::IndexedSourceCallScope;
    const auto readable=[](const void* pointer,uint64_t bytes){
        const auto base=reinterpret_cast<uintptr_t>(kernel::g_base);
        const auto host=reinterpret_cast<uintptr_t>(pointer);
        if(host>=base&&host-base<=UINT32_MAX)Scope::RequireReadable(uint32_t(host-base),bytes);
    };
    // Explicit native views have known CPU reads. A source header or custom
    // image reader still needs the ordinary materialization path.
    if((g_native_return_links&&g_native_return_links->Pending())||OwnedNativeReturnPending()||
       (_mm_getcsr()&0x1f80u)!=0x1f80u)return {};
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(temp_recomp::ObservingConsumerInput())return {};
#endif
    for(const auto* surface:{&state.rt,&state.zs}){
        if(surface->header||surface->storage.image.reader)return {};
        readable(surface->storage.image.bytes.data(),surface->storage.image.bytes.size());
        readable(surface->storage.mirror_data,surface->storage.mirror_bytes);
    }
    const auto sampled=g_backend->SampledImageStages(state);
    for(unsigned stage=0;stage<4;++stage)if(sampled>>stage&1){
        const auto& image=state.images[stage];
        const auto& palette=state.palette_views[stage];
        if(state.textures[stage]||state.palettes[stage]||image.reader)return {};
        readable(image.bytes.data(),image.bytes.size());
        readable(palette.colours,uint64_t(palette.count)*4);
    }
    std::array<temp_recomp::IndexedSourceAttributeSpan,16> spans{};
    for(unsigned slot=0;slot<spans.size();++slot){
        const auto& span=plan.spans[slot];
        const auto type=plan.layout.inputs[slot].type;
        if(span.stride)spans[slot]={span.physical,span.stride,span.bytes,gpu::StorageOf(type).bytes,uint8_t(type)};
    }
    auto selected=prepared.Select(lease,command,indices,spans,range.Minimum(),range.Maximum(),plan.constants,
                                  plan.layout.pretransformed);
    if(!selected)return {};
    auto textures=g_inline_textures.Capture<false>(state,g_compat_simple,mem::kPhysicalSize,
        [](uint32_t at){return mem::VirtualFromPhysical(at);},
        [&](uint32_t at,uint32_t bytes){Scope::RequireReadable(at,bytes);return lease.Contains(at,bytes);},
        [](uint32_t at){return HostPtr(at);},sampled);
    auto geometry=std::move(selected->geometry);
    if (textures && textures->bytes) {
        geometry = xdk::AttachPreparedIndexedTextures(std::move(geometry), *textures);
        if (!geometry) return {};
    }
    auto carry=g_indexed_carryover;
    for(unsigned slot=0;slot<spans.size();++slot){
        const auto& attr=selected->layout.attributes[slot];
        if(attr.format)carry.Set(slot,gpu::DecodeVertexAttribute(gpu::VertexFormat(attr.format),
            std::span(selected->row).subspan(attr.offset,attr.bytes)));
    }
    g_indexed_carryover=carry;
    return geometry;
}
#endif

void EndInlineIndexed(
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    temp_recomp::IndexedCommandExtent command = {}
#endif
){
    const auto indices=g_inline_indices.Indices();if(indices.empty())return;
    RequireNoNativePushRecording("An inline indexed draw");
    const uint32_t vertex_base=g_inline_indices.VertexBase();
    if(!g_inline_batch.Empty()||!g_im_vertices.empty())throw std::invalid_argument("Mixed indexed/immediate primitive is unsupported");
    const uint32_t primitive=g_im_prim,count=uint32_t(indices.size());
    if(!primitive||primitive>10||!g_backend||!g_backend->SupportsRecordedGeometry())
        throw std::invalid_argument("Source indexed primitive requires recorded native geometry");
#if TEMP_RECOMP_OBSERVED_FENCE_3925
    // Fixed inputs to SyncDeferred. Lighting and vertex reads validate their
    // own dynamic spans under their existing leases.
    using Scope=temp_recomp::IndexedSourceCallScope;
    Scope::MaterializeForAccess(kDevicePtr,4);
    Scope::MaterializeForAccess(kDevice,XDK_CDevice_Size);
    Scope::MaterializeForAccess(kTextureState,4*kStageStates*4);
    Scope::MaterializeForAccess(kRenderState+82*4,62*4);
#endif
    PublishInlineVertexPrograms();SyncDeferred();
    gpu::RecordedStateSnapshot publication(g_state,g_backend->StatePublicationEpoch());
    auto&snapshot=publication.Get();
    if(xdk::SourceCommandTraceEnabled()){
        static unsigned traces=0;
        if(traces++<4){
            LOGR("inline pixel inputs: program %u stages %u modes %08X final %08X %08X",
                unsigned(snapshot.ps!=nullptr),snapshot.ps?snapshot.ps->def[53]:0,
                g_compat_simple[0x1e70/4],g_compat_simple[0x288/4],g_compat_simple[0x28c/4]);
            for(unsigned stage=0;stage<4;++stage){
                const auto at=(0x1b00+stage*0x40)/4;
                LOGR("inline texture inputs %u: offset %08X format %08X address %08X control %08X pitch %08X filter %08X rect %08X palette %08X",
                    stage,g_compat_simple[at],g_compat_simple[at+1],g_compat_simple[at+2],
                    g_compat_simple[at+3],g_compat_simple[at+4],g_compat_simple[at+5],
                    g_compat_simple[at+7],g_compat_simple[at+8]);
            }
        }
    }
    std::shared_ptr<const temp_recomp::GeometryRecord>geometry;
#if TEMP_RECOMP_OBSERVED_FENCE_3925
    bool committed_geometry=false;
#endif
    {
        TEMP_XBE_ZONE("Native indexed geometry capture");
        mem::BackingLease lease;
        const auto index_range=g_inline_indices.PrepareRange();
        // Describe validates the complete extent of each physical input before
        // passing it here. The lease keeps this mapping proof valid for all of them.
        const bool physical_window_mapped=bool(lease.PhysicalMappingToken(mem::kContiguousBase,mem::kPhysicalSize));
#if TEMP_RECOMP_OBSERVED_FENCE_3925
        const bool prepared_indices=command.begin&&!vertex_base&&!g_inline_indices.Arrays();
        const auto* prepared=prepared_indices?temp_recomp::IndexedPreparedDraws::Current(g_backend.get()):nullptr;
        auto* committed=prepared_indices&&!prepared?temp_recomp::IndexedWriterCollection::Current():nullptr;
        if(committed&&!temp_recomp::IndexedCommittedDraws::HasPendingBank(*committed))committed=nullptr;
#endif
        const auto require_vertex_input = [](uint32_t address, uint32_t bytes) {
            RequireNativeReturnData(address, bytes);
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
            temp_recomp::IndexedSourceCallScope::RequireReadable(address, bytes);
#endif
        };
        const xdk::IndexedSourceMemory source_memory{mem::kKernelDataSize, mem::kPhysicalSize, mem::kContiguousBase,
            physical_window_mapped,
#if TEMP_RECOMP_OBSERVED_FENCE_3925
            prepared || committed
#else
            false
#endif
        };
        const auto plan = [&] {
        try {
            return xdk::DescribeIndexedDraw(g_inline_vertex_inputs, g_inline_indices, index_range, snapshot,
                g_indexed_carryover, source_memory, [](uint32_t at) { return R32(at); },
                [](uint32_t at) { return mem::PhysicalFromVirtualInline(at); }, require_vertex_input,
                [&](uint32_t at, uint32_t bytes) { return lease.Contains(at, bytes); });
        }catch(const std::invalid_argument&e){
            // Failure-only, bounded evidence. Preserve the rejection; never
            // fabricate missing attributes or alter the selected program.
            uint16_t used=0;const bool known=snapshot.vs&&snapshot.vs->native_program&&gpu::VertexInputUsage(*snapshot.vs->native_program,used);
            LOGR("indexed source rejected: %s primitive %u indices %u bounds %u..%u entry %zu inputs %04X known %u program %016llX",
                e.what(),primitive,count,index_range.Minimum(),index_range.Maximum(),g_shader_bindings.Entry(),used,unsigned(known),
                static_cast<unsigned long long>(snapshot.vs&&snapshot.vs->native_program?snapshot.vs->native_program->Key():0));
            const uint32_t cpu_entry=Dev(XDK_CDevice_VertexProgramStart),record=Dev(XDK_CDevice_VertexShader);
            LOGR("indexed selection evidence: cpu_entry %u cpu_handle %08X native_handle %08X record %08X flags %08X source_entry %u source_pending %u",
                cpu_entry,Dev(XDK_CDevice_VertexShaderHandle),snapshot.vs_handle,record,
                record&&lease.Contains(record,8)?R32(record+4):0,g_inline_vertex_selection.Entry(),unsigned(g_inline_vertex_selection.Pending()));
            try{const auto cpu_program=g_shader_bindings.ProgramAt(cpu_entry,NativeProgramFactory);uint16_t cpu_used=0;
                const bool cpu_known=gpu::VertexInputUsage(*cpu_program,cpu_used);
                LOGR("indexed CPU-entry program: key %016llX inputs %04X known %u",static_cast<unsigned long long>(cpu_program->Key()),cpu_used,unsigned(cpu_known));
            }catch(const std::exception&why){LOGR("indexed CPU-entry program unavailable: %s",why.what());}
            if(gpu::HasNativeVertexLayout(snapshot))for(unsigned slot=0;slot<16;++slot){
                const auto&input=snapshot.vs->native_layout->Description().inputs[slot];
                LOGR("indexed input evidence %u: raw_format %08X raw_offset %08X stream %d type %u offset %u current %08X %08X %08X %08X",
                    slot,g_trace_vertex_formats[slot],g_trace_vertex_offsets[slot],input.stream,unsigned(input.type),input.offset,
                    std::bit_cast<uint32_t>(g_im_attr[slot*4]),std::bit_cast<uint32_t>(g_im_attr[slot*4+1]),
                    std::bit_cast<uint32_t>(g_im_attr[slot*4+2]),std::bit_cast<uint32_t>(g_im_attr[slot*4+3]));
            }
            xdk::DumpSourceCommands();
            if(known)for(size_t n=0;n<std::min<size_t>(136,snapshot.vs->native_program->Size());++n){
                const auto i=snapshot.vs->native_program->Read(n);
                LOGR("indexed source instruction %zu: ops %u %u operands %u:%u %u:%u %u:%u writes %u:%u %u:%u output %u:%u scalar %u end %u",
                    n,unsigned(i.vector),unsigned(i.scalar),unsigned(i.a.kind),i.a.index,unsigned(i.b.kind),i.b.index,unsigned(i.c.kind),i.c.index,
                    i.vector_write.temporary,i.vector_write.mask,i.scalar_write.temporary,i.scalar_write.mask,unsigned(i.output),i.output_mask,unsigned(i.output_scalar),unsigned(i.end));
                if(i.end)break;
            }
            throw;
        }}();
#if TEMP_RECOMP_OBSERVED_FENCE_3925
        if(prepared)geometry=TryPreparedIndexedDraw3925(*prepared,lease,command,indices,index_range,plan,snapshot);
        if(committed){
            const temp_recomp::IndexedCommittedDraws draw(*g_backend,*committed);
            geometry=TryPreparedIndexedDraw3925(draw,lease,command,indices,index_range,plan,snapshot);
            committed_geometry=bool(geometry);
        }
        if(geometry){snapshot.base_vertex=0;snapshot.index_buffer=snapshot.index_data=0;}
        if(!geometry){
        Scope::RequireReadable(mem::kContiguousBase,mem::kPhysicalSize);
#endif
        gpu::Assembled mesh;
        auto next_current=g_indexed_carryover;
        const auto coalesced_plan = xdk::SelectIndexedDrawLayout(plan, [] {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            return temp_recomp::ObservingConsumerInput();
#else
            return false;
#endif
        }, [] {
            if (diag::Perf()) LOG_FIRST(1,"native complete typed vertex row: original validated spans,one GPU input row");
        });
        const bool packed_rows=coalesced_plan&&std::any_of(coalesced_plan->spans.begin(),coalesced_plan->spans.end(),[](const auto&span){return (span.stride&3)!=0;});
        const auto&draw_plan=coalesced_plan?*coalesced_plan:plan;
        static const std::optional<bool> indexed_layout_override = []() -> std::optional<bool> {
            const char* value = std::getenv("TEMP_RECOMP_DIRECT_INDEXED_LAYOUT");
            if (!value) return std::nullopt;
            if (!std::strcmp(value, "0")) return false;
            if (!std::strcmp(value, "1")) return true;
            throw std::invalid_argument("TEMP_RECOMP_DIRECT_INDEXED_LAYOUT must be 0 or 1");
        }();
        // The native renderer consumes the layout from the owned geometry.
        // Keep the legacy state layout for consumers that need source metadata.
        const bool direct_layout = indexed_layout_override ? *indexed_layout_override :
            !g_backend->UsesSourceStateTables()
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            && !temp_recomp::ObservingConsumerInput()
#endif
            ;
        const auto cached_alias = [](uint32_t address) {
            return temp_recomp::GuestPhysicalToVirtual(address,mem::kContiguousBase,mem::kPhysicalSize);
        };
        const auto source_pointer = [&](uint32_t address) {
            return static_cast<const uint8_t*>(HostPtr(cached_alias(address)));
        };
        xdk::PrepareIndexedAssembly(snapshot, draw_plan, g_indexed_carryover, direct_layout, source_pointer);
        static const bool producer_upload=[] {const char*v=std::getenv("TEMP_RECOMP_DIRECT_GEOMETRY_UPLOAD");
            if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
            throw std::invalid_argument("TEMP_RECOMP_DIRECT_GEOMETRY_UPLOAD must be0or1");}();
        const xdk::IndexedAssemblyInputs assembly{plan, draw_plan, index_range, primitive, indices.back(), direct_layout};
        const auto assemble_inputs = [&] {
            return xdk::AssembleIndexedDrawInputs(assembly, snapshot, next_current, mesh, temp_recomp::XboxVertexBytes,
                producer_upload ? std::addressof(*g_backend) : nullptr, diag::Perf(), source_pointer, [&] {
                    if(xdk::SourceCommandTraceEnabled())LOG_FIRST(4,"native retained indexed inputs: mask %04X known %04X program %016llX",plan.constants,g_indexed_carryover.Known(),static_cast<unsigned long long>(snapshot.vs->native_program?snapshot.vs->native_program->Key():0));
                });
        };
        const bool reuse_census = diag::Perf() && temp_recomp::GeometrySourceCensus::Enabled();
        const xdk::IndexedSourceInput source_input{plan, g_indexed_carryover, indices, primitive,
            index_range.Minimum(), uint32_t(bool(coalesced_plan)) | (uint32_t(direct_layout) << 1) |
                (uint32_t(packed_rows) << 2)};
        const auto resolve_source = [&](uint32_t physical, uint32_t bytes) -> const void* {
            const auto at = mem::VirtualFromPhysical(physical);
            return lease.Contains(at, bytes) ? HostPtr(at) : nullptr;
        };
        auto [assembled_inputs, geometry_core, publish_core] = xdk::CaptureIndexedSourceInputs(
            source_input, snapshot, draw_plan, next_current, mesh, producer_upload, reuse_census,
            resolve_source, assemble_inputs);
        if(!assembled_inputs){g_indexed_carryover=next_current;g_inline_indices.Reset();g_im_prim=0;return;}
        const auto sampled_images=g_backend->SampledImageStages(snapshot);
        static const bool trace_image_usage=[] {const char*v=std::getenv("TEMP_RECOMP_SHADER_IMAGE_USAGE");return v&&!std::strcmp(v,"1");}();
        if(trace_image_usage){
            static bool reported=false,reported_omission=false;
            if(!reported){reported=true;LOGR("image usage producer: selected %u native_pixel %u valid_modes %u operations %u %u %u %u",
                unsigned(sampled_images),unsigned(gpu::HasNativePixelCombiner(snapshot)),unsigned(gpu::ValidPixelTextureModes(snapshot.pixel_texture)),
                unsigned(snapshot.pixel_texture.operations[0]),unsigned(snapshot.pixel_texture.operations[1]),unsigned(snapshot.pixel_texture.operations[2]),unsigned(snapshot.pixel_texture.operations[3]));}
            if(sampled_images!=15&&!reported_omission){reported_omission=true;LOGR("image usage producer: omitting non-sampling stages selected %u",unsigned(sampled_images));}
        }
        std::array<temp_recomp::GeometryRecord::SharedPayload,8>payloads{};
        size_t payload_count=0;
        const size_t texture_bytes=g_inline_textures.CaptureGeometryOwners(snapshot,g_compat_simple,mem::kPhysicalSize,
            [](uint32_t at){return mem::VirtualFromPhysical(at);},
            [&](uint32_t at,uint32_t bytes){RequireNativeReturnData(at,bytes);return lease.Contains(at,bytes);},[](uint32_t at){return HostPtr(at);},sampled_images,
            [&](auto&& owner,size_t bytes) noexcept {payloads[payload_count++]={std::move(owner),bytes};}).value_or(0);
        CaptureNativeReturnDrawSurfaces(snapshot,CaptureNativeReturnSurface);
        CheckNativeReturnDraw(snapshot);
        {
        TEMP_XBE_ZONE("Native indexed immutable capture");
        static const bool transfer=[] {const char*v=std::getenv("TEMP_RECOMP_GEOMETRY_TRANSFER");
            if(!v||!std::strcmp(v,"1"))return true;if(!std::strcmp(v,"0"))return false;
            throw std::invalid_argument("TEMP_RECOMP_GEOMETRY_TRANSFER must be0or1");}();
        static bool transfer_reported=false;
        const auto vertex_bytes=diag::Perf()&&transfer&&!transfer_reported?mesh.vertices.size()*sizeof(float):0;
        const auto index_bytes=diag::Perf()&&transfer&&!transfer_reported?mesh.indices.size()*sizeof(uint32_t):0;
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
        if (command.begin) {
            if (auto* collection = temp_recomp::IndexedWriterCollection::Current()) {
                const auto entry = collection->Consume(lease,command,indices);
                if (entry && !vertex_base && !g_inline_indices.Arrays() && !geometry_core &&
                    !plan.constants && !reuse_census && !xdk::SourceCommandTraceEnabled()
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
                    && !temp_recomp::ObservingConsumerInput()
#endif
                ) {
                    geometry = temp_recomp::IndexedSharedUpload::TryDraw(*collection,*entry,lease,
                        *g_backend,mesh,index_range,std::span(payloads).first(payload_count),
                        texture_bytes,[](uint32_t at,uint32_t bytes){
                            return !g_native_return_links || (!g_native_return_links->Overlaps(at,bytes) &&
                                !g_native_return_links->ReportOverlaps(at,bytes));
                        });
                }
            }
        }
#endif
        if (!geometry) {
            const auto allow_queue_borrow = [] {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
                if (temp_recomp::ObservingConsumerInput()) return false;
#endif
                return !xdk::SourceCommandTraceEnabled();
            };
            geometry = xdk::CaptureIndexedDrawGeometry(*g_backend, mesh, geometry_core, publish_core,
                texture_bytes, std::span(payloads).first(payload_count), transfer, allow_queue_borrow);
        }
        if(diag::Perf()&&transfer&&!transfer_reported&&((vertex_bytes&&mesh.vertices.empty())||(index_bytes&&mesh.indices.empty()))){
            LOGR("native geometry storage transferred: vertices %zu indices %zu",mesh.vertices.empty()?vertex_bytes:0,mesh.indices.empty()?index_bytes:0);transfer_reported=true;
        }
        if(diag::Perf()){
            const size_t retained=texture_bytes,own=geometry->Bytes()-retained;
            ++gpu::g_perf_indexed_payload[0];gpu::g_perf_indexed_payload[1]+=own;
            gpu::g_perf_indexed_payload[2]+=retained;gpu::g_perf_indexed_payload[3]+=retained;
            if(geometry->Bytes()>(256u<<10))++gpu::g_perf_indexed_payload[own+retained>(256u<<10)?5:4];
        }
        }
        g_indexed_carryover=next_current;
#if TEMP_RECOMP_OBSERVED_FENCE_3925
        }
#endif
    } // All geometry is owned before any renderer queue wait.
    xdk::PublishIndexedDrawGeometry(*g_backend, publication, count, std::move(geometry));
#if TEMP_RECOMP_OBSERVED_FENCE_3925
    if(committed_geometry){
        if(auto* collection=temp_recomp::IndexedWriterCollection::Current()){
            const mem::BackingLease lease;
            collection->Consume(lease,command,indices);
        }
    }
#endif
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    if (command.begin)
        if (auto* scope = temp_recomp::IndexedCommandPublicationScope::Current())
            scope->Confirm(command, indices);
#endif
    if(xdk::SourceCommandTraceEnabled()){LOG_FIRST(4,"native inline indexed draw: primitive %u indices %u",primitive,count);}
    g_inline_indices.Reset();g_im_prim=0;
}

void TraceInlineIndexedInputs(uint32_t method,uint32_t count){
    if(!xdk::SourceCommandTraceEnabled())return;
    static unsigned traces=0;const auto sample=traces++;if(sample!=0&&sample!=1&&sample!=50&&sample!=500&&sample!=5000&&sample!=50000)return;
#if TEMP_SOURCE_DEVICE
    const auto entry=g_inline_vertex_selection.Entry();
#else
    const auto entry=Dev(XDK_CDevice_VertexProgramStart);
#endif
    LOGR("indexed inputs:method %04X count %u primitive %u shader %08X binding_active %u entry %u native_layout %u native_program %u",
        method,count,g_im_prim,g_state.vs_handle,unsigned(g_shader_bindings.Active()),entry,
        unsigned(gpu::HasNativeVertexLayout(g_state)),unsigned(gpu::HasNativeVertexProgram(g_state)));
    if(gpu::HasNativeVertexLayout(g_state)){
        const auto&layout=g_state.vs->native_layout->Description();
        for(unsigned i=0;i<16;++i){
            const auto&a=layout.inputs[i];if(a.stream<0||a.type==gpu::VertexFormat::None)continue;
            const auto&stream=g_state.streams[a.stream];uint32_t data=0;
            {mem::BackingLease lease;if(stream.vb&&lease.Contains(stream.vb,8))data=R32(stream.vb+4);}
            LOGR("indexed input %u:stream %d type %u offset %u layout_stride %u stride %u vb %08X data %08X host %u",
                i,a.stream,unsigned(a.type),a.offset,layout.stream_stride[a.stream],stream.stride,stream.vb,data,unsigned(stream.data!=nullptr));
        }
    }
    unsigned active=0;
    for(unsigned i=0;i<16;++i)if((g_trace_vertex_formats[i]&255)!=2&&g_trace_vertex_formats[i]){
        ++active;LOGR("raw indexed input %u:format %08X offset %08X",i,g_trace_vertex_formats[i],g_trace_vertex_offsets[i]);
    }
    LOGR("raw indexed inputs:active %u first_format %08X",active,g_trace_vertex_formats[0]);
    try{auto p=g_shader_bindings.ProgramAt(entry,NativeProgramFactory);
        uint16_t used=0;gpu::VertexInputUsage(*p,used);LOGR("indexed input program:entry %u instructions %zu inputs %04X key %016llX",entry,p->Size(),used,static_cast<unsigned long long>(p->Key()));
    }catch(const std::exception&e){LOGR("indexed input program unavailable:%s",e.what());}
}

bool TryInlineVertexSelectionPacket(uint32_t head,uint32_t source,uint32_t words){
    const auto method=head&0x1ffc;
    if((head&0xe000)||(method!=0x1e94&&method!=0x1e98&&method!=0x1ea0))return false;
    if(!words&&head==method)return true;
    if(head!=(words<<18|method)||!words||words>(method==0x1e94?2u:1u)||g_im_prim||!g_inline_batch.Empty())
        throw std::invalid_argument("Unsupported inline vertex selection packet");
    std::array<uint32_t,2>values{};
    {mem::BackingLease lease;if(!lease.Contains(source,words*4))throw std::invalid_argument("Unmapped vertex selection packet");
     for(unsigned i=0;i<words;++i)values[i]=R32(source+i*4);}
    auto next=g_inline_vertex_selection;
    if(method==0x1e94){next.Mode(values[0]);if(words==2)next.Context(values[1]);}
    else if(method==0x1e98)next.Context(values[0]);
    else next.Start(values[0]);
    g_inline_vertex_selection=next;return true;
}

bool TryInlineVertexProgramPacket(uint32_t head,uint32_t source,uint32_t words){
    const auto method=head&0x1ffc;
    if((head&0xe000)|| (method!=0x1e9c&&method!=0xb00))return false;
    if(method==0xb00&&head==0xb00&&!words)return true; // Empty method packet is a no-op.
    if(g_im_prim||!g_inline_batch.Empty())throw std::invalid_argument("Vertex-program upload inside an active primitive");
    if(method==0x1e9c){
        if(head!=0x41e9c||words!=1)throw std::invalid_argument("Unsupported inline program-load packet");
        mem::BackingLease lease;if(!lease.Contains(source,4))throw std::invalid_argument("Unmapped inline program-load cursor");
        g_inline_vertex_program.Seek(R32(source));return true;
    }
    const auto first=g_inline_vertex_program.Plan(head,words);
    std::array<uint32_t,32>tokens;
    {mem::BackingLease lease;if(!lease.Contains(source,words*4))throw std::invalid_argument("Unmapped inline vertex program");
     for(unsigned i=0;i<words;++i)tokens[i]=R32(source+i*4);}
    const std::span<const uint32_t>fragment{tokens.data(),words};
    auto decode=[](std::span<const uint32_t>data){
        TEMP_XBE_ZONE("Native vertex fragment decode");
        xdk::SourceVertexInstructions input(data);std::vector<gpu::VertexInstruction>code;code.reserve(input.Size());
        for(size_t i=0;i<input.Size();++i)code.push_back(input.Read(i));return gpu::CreateNativeVertexProgram(std::move(code));
    };
    std::shared_ptr<const gpu::VertexProgram>native;bool reused=false;
    if(xdk::InlineVertexProgramCache::Enabled()){auto result=g_inline_vertex_program_cache.Get(fragment,xdk::InlineVertexProgramCache::Hash(fragment),decode);native=std::move(result.first);reused=result.second;}
    else native=decode(fragment);
    if(diag::Perf())++gpu::g_perf_inline_program_cache[reused?0:1];
    g_shader_bindings.LoadFragment(first,std::move(native));g_inline_vertex_program.Commit(words);
    if(xdk::SourceCommandTraceEnabled()){LOG_FIRST(4,"native inline vertex-program upload: slot %u instructions %u",first,words/4);}
    return true;
}

uint32_t TryInlineBufferReturnPatch(uint32_t at,uint32_t end,std::optional<NativeExternalConstantSpan>*borrowed=nullptr){
    if(end<at||end-at<4)return 0;
    const auto head=R32(at);
    const uint32_t words=head==0x40110?13:head==0x86308?9:0;
    if(!words||end-at<words*4)return 0;
    ReadNativeReturnData(at,words*4);
    if(g_native_return_links&&g_native_return_links->Full())DrainNativeReturns("journal capacity");
    std::array<uint32_t,13>w{};
    {mem::BackingLease lease;if(!lease.Contains(at,words*4))throw std::invalid_argument("Unmapped return-copy command envelope");
     for(unsigned i=0;i<words;++i)w[i]=R32(at+i*4);}
    const auto plan=xdk::ReadBufferReturnPatch(std::span<const uint32_t>(w.data(),words),mem::PhysicalFromVirtualInline(at),
        g_buffer_copy_format,g_buffer_copy_pitch,g_buffer_copy_operation,mem::kKernelDataSize,mem::kPhysicalSize);
    if(!plan)return 0;
    TEMP_XBE_ZONE("Native command return-link copy");
    const char* envelope=words==13?"13-word waited":"9-word compact";
    TEMP_XBE_ZONE_TEXT(envelope,std::strlen(envelope));
    const uint32_t source=mem::VirtualFromPhysical(plan->source),destination=mem::VirtualFromPhysical(plan->destination);
    if(!g_backend||g_im_prim||!g_inline_batch.Empty()||
       (destination>=g_scratch_push&&uint64_t(destination)<uint64_t(g_scratch_push)+g_scratch_size))
        throw std::invalid_argument("Unsupported return-copy submission context");
    if(g_native_return_links&&BatchedVisibilityCompletion()&&!g_native_return_links->Pending()&&g_visibility_reports.Outstanding())
        g_visibility_reports.DrainPending(*g_backend,PublishNativeVisibilityReport);
    ReadNativeReportData(source,4);ReadNativeReportData(destination,4);
    uint32_t prior=0;
    mem::BackingMapToken mapping;
    {mem::BackingLease lease;
     if(!lease.Contains(source,4)||!lease.Contains(destination,4)||NativeReturnWord(source)!=plan->continuation)
        throw std::invalid_argument("Buffer return-copy source/continuation mismatch");
     mapping=lease.PhysicalMappingToken(source,4);
     if(!mapping||mapping!=lease.PhysicalMappingToken(destination,4))throw std::invalid_argument("Return-copy requires stable physical backing");
     prior=NativeReturnWord(destination);}
    SyncDeferred();
    if(g_native_return_links){
        // SyncDeferred may have committed a dependency. Re-read the logical
        // prior word after it so sequential publication remains exact.
        mem::BackingLease lease;
        if(mapping!=lease.PhysicalMappingToken(source,4)||mapping!=lease.PhysicalMappingToken(destination,4)||
           NativeReturnWord(source)!=plan->continuation||NativeReturnWord(destination)!=prior)
            throw std::invalid_argument("Native return input changed during state preparation");
        const auto sequence=g_native_return_links->Append({source,destination,plan->continuation,prior,mapping});
        if(borrowed)*borrowed=NativeExternalConstantSpan{g_native_return_links,sequence,
            mem::VirtualFromPhysical(plan->buffer),destination,source,plan->continuation,
            at+(words-2)*4,w[words-2],mapping};
        return words-2;
    }
    CompleteNativeGpuWork("physical return copy");
    {mem::BackingLease lease;
     const bool same_mapping=bool(mapping)&&mapping==lease.PhysicalMappingToken(source,4)&&mapping==lease.PhysicalMappingToken(destination,4);
     const bool source_mapped=lease.Contains(source,4),destination_mapped=lease.Contains(destination,4);
     const auto source_now=source_mapped?R32(source):0,destination_now=destination_mapped?R32(destination):0;
     if(!same_mapping||!source_mapped||!destination_mapped||source_now!=plan->continuation||destination_now!=prior){
        LOGR("return-copy rejected: source %08X destination %08X same_mapping %u mapped %u %u source %08X expected %08X destination %08X prior %08X",
             source,destination,unsigned(same_mapping),unsigned(source_mapped),unsigned(destination_mapped),source_now,plan->continuation,destination_now,prior);
        xdk::DumpSourceCommands();
        throw std::invalid_argument("Buffer return-copy backing/content changed during completion");
     }
     W32(destination,plan->continuation);}
    xdk::TraceSourceCommand("return-patch",source,destination,plan->continuation,Dev(XDK_CDevice_Time));
    if(xdk::SourceCommandTraceEnabled()){LOG_FIRST(4,"native command return-link copy: %08X -> %08X value %08X",source,destination,plan->continuation);}
    return words-2; // Leave the original JUMP and continuation NOP for routed execution.
}

// Automatic complete constant-buffer execution at an existing return-link
// boundary. No retained decoded cache,guest allocation or new image storage.
std::atomic<bool>g_native_constant_buffers_enabled{false};
void InitializeNativeConstantBuffers(){
    const char*value=std::getenv("TEMP_RECOMP_NATIVE_CONSTANT_BUFFERS");
    if(value&&std::strcmp(value,"0")&&std::strcmp(value,"1"))
        throw std::invalid_argument("TEMP_RECOMP_NATIVE_CONSTANT_BUFFERS must be0or1");
    g_native_constant_buffers_enabled.store(value&&!std::strcmp(value,"1"),std::memory_order_release);
}
template<bool Observe>
bool TryNativeConstantBuffer(const NativeExternalConstantSpan&span,xdk::CommandStreamCursor&cursor,
        temp_recomp::SourceGraphicsScope<Observe>&traffic){
    if(!g_backend||g_im_prim||!g_inline_indices.Empty()||!g_inline_batch.Empty()||
       span.tail<=span.buffer||((span.buffer|span.tail)&3))return false;
    const uint32_t bytes=span.tail-span.buffer;
    if(bytes<28||bytes/4>xdk::InlineConstantBufferPlan::MaxWords)return false;
    auto valid=[&](mem::BackingLease&lease){
        return g_native_return_links&&g_native_return_links->BorrowsConstantBody(span)&&
            lease.Contains(span.buffer,bytes+4)&&lease.Contains(span.source,4)&&
            span.mapping==lease.PhysicalMappingToken(span.buffer,bytes+4)&&
            span.mapping==lease.PhysicalMappingToken(span.source,4)&&
            !g_native_return_links->ReportOverlaps(span.source,4)&&NativeReturnWord(span.source)==span.continuation;
    };
    // LOAD would prepare centering at this same initial boundary. Never wait or
    // run opaque graphics services under the allocator/backing lease.
    {mem::BackingLease lease;if(!valid(lease)||R32(span.buffer)!=kVscPush)return false;}
    PrepareNativeReturnCentre();
    uint32_t first=0,vectors=0,packets=0;
    {
        mem::BackingLease lease;if(!valid(lease))return false;
        const auto plan=xdk::ReadInlineConstantBuffer(bytes/4,[&](uint32_t word){return R32(span.buffer+word*4);});
        if(!plan)return false;
        // Same routed word budget,checked before any native constant mutation.
        cursor.Consume(plan->source_words);
        first=plan->first;vectors=plan->vectors;packets=plan->count;
        uint32_t reg=first;
        for(unsigned i=0;i<plan->count;++i){const auto&part=plan->spans[i];
            std::memcpy(const_cast<std::array<float,4>*>(&g_state.vsc[reg]),HostPtr(span.buffer+part.word_offset*4),part.words*4);
            traffic.ConstantPacket(part.words);
            TEMP_XBE_CONSTANT_CONSUME(span.buffer+(part.word_offset-1)*4,part.header,part.words,1u);
            reg+=part.words/4;
        }
        g_state.Mark(&g_state.vsc[first],size_t(vectors)*16);
    }
    // Contiguous nonwrapping registers are written once. Only these two source
    // fixups do arithmetic;retain their original ascending order after copying.
    if(first<=kVscFoldOffset&&kVscFoldOffset-first<vectors)CentreVsConstant(kVscFoldOffset);
    if(first<=kVscScreen&&kVscScreen-first<vectors)CentreVsConstant(kVscScreen);
    g_inline_constants.Observe(first,vectors*4);
    traffic.Add(temp_recomp::SourceGraphicsMetric::NativeConstantCalls);
    traffic.Add(temp_recomp::SourceGraphicsMetric::NativeConstantVectors,vectors);
    traffic.Add(temp_recomp::SourceGraphicsMetric::NativeConstantBufferCalls);
    traffic.Add(temp_recomp::SourceGraphicsMetric::NativeConstantBufferPackets,packets);
    traffic.Add(temp_recomp::SourceGraphicsMetric::NativeConstantBufferVectors,vectors);
    traffic.Add(temp_recomp::SourceGraphicsMetric::NativeConstantBufferWords,bytes/4);
    return true;
}

// reads the commands pushed since the last call: vertex data between a begin and an end is drawn, the rest is skipped
// Complete supported attribute records update existing native float4 registers.
// Caller already validated header bits and the full source span. Partial,
// repeating, misaligned and unknown records retain the component reader below.
template<bool Observe>
#if defined(__clang__) || defined(__GNUC__)
__attribute__((always_inline)) inline
#elif defined(_MSC_VER)
__forceinline
#else
inline
#endif
bool NativeVertexAttributePacket(uint32_t head,uint32_t source,uint32_t words) {
    using Metric=temp_recomp::SourceGraphicsMetric;
    Metric kind=Metric::NativeAttributePacketFloat4;
    const uint32_t method=head&0x1FFC;
    if((head&0x40000000)||!words)return false;
    auto emit=[](uint32_t slot) {
        // A complete record sets the attribute's current value, which an array draw without that attribute reads
        // (D3D's SetVertexShader writes a white diffuse and a black specular this way for an FVF without them).
        g_indexed_carryover.Set(slot,{g_im_attr[slot*4],g_im_attr[slot*4+1],g_im_attr[slot*4+2],g_im_attr[slot*4+3]});
        if(g_im_prim) {
            g_im_mask|=1u<<slot;
            if(!slot)AppendImmediateVertex();
        }
    };
    if(method>=0x1A00&&method<0x1B00) {
        if((method&15)||(words&3)||words>(0x1B00-method)/4)return false;
        for(uint32_t i=0;i<words;i+=4) {
            const uint32_t slot=(method-0x1A00)/16+i/4,at=source+i*4;
            temp_recomp::WriteVertexFloat4(g_im_attr,slot,R32(at),R32(at+4),R32(at+8),R32(at+12));emit(slot);
        }
    }else if(method>=0x1880&&method<0x1900) {
        kind=Metric::NativeAttributePacketFloat2;
        if((method&7)||(words&1)||words>(0x1900-method)/4)return false;
        for(uint32_t i=0;i<words;i+=2) {
            const uint32_t slot=(method-0x1880)/8+i/2,at=source+i*4;
            temp_recomp::WriteVertexFloat2(g_im_attr,slot,R32(at),R32(at+4));emit(slot);
        }
    }else if(method>=0x1900&&method<0x1940) {
        kind=Metric::NativeAttributePacketSint16x2;
        if(words>(0x1940-method)/4)return false;
        for(uint32_t i=0;i<words;++i) {
            const uint32_t slot=(method-0x1900)/4+i;
            temp_recomp::WriteVertexSint16x2(g_im_attr,slot,R32(source+i*4));emit(slot);
        }
    }else if(method>=0x1980&&method<0x1A00) {
        kind=Metric::NativeAttributePacketSint16x4;
        if((method&7)||(words&1)||words>(0x1A00-method)/4)return false;
        for(uint32_t i=0;i<words;i+=2) {
            const uint32_t slot=(method-0x1980)/8+i/2,at=source+i*4;
            temp_recomp::WriteVertexSint16x4(g_im_attr,slot,R32(at),R32(at+4));emit(slot);
        }
    }else if(method>=0x1940&&method<0x1980) {
        kind=Metric::NativeAttributePacketUnorm8;
        if(words>(0x1980-method)/4)return false;
        for(uint32_t i=0;i<words;++i) {
            const uint32_t slot=(method-0x1940)/4+i;
            temp_recomp::WriteVertexUnorm8(g_im_attr,slot,R32(source+i*4));emit(slot);
        }
    }else if(method==0x1500&&words==3) {
        kind=Metric::NativeAttributePacketPosition3;
        temp_recomp::WriteVertexFloat4(g_im_attr,0,R32(source),R32(source+4),R32(source+8),0x3f800000);emit(0);
    }else if(method==0x1518&&words==4) {
        kind=Metric::NativeAttributePacketPosition4;
        temp_recomp::WriteVertexFloat4(g_im_attr,0,R32(source),R32(source+4),R32(source+8),R32(source+12));emit(0);
    }else return false;
    if constexpr(Observe) {
        temp_recomp::RecordSourceGraphics(kind);
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeAttributePacketCalls);
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeAttributePacketWords,words);
    }
    return true;
}

void AppendInlineArray(uint32_t source,uint32_t words){
    xdk::AppendInlineVertexPacket(g_inline_batch, g_inline_vertex_inputs, g_state, g_im_prim, words,
        g_im_capture.Active() || !g_im_vertices.empty(), [&](uint32_t i) { return R32(source + i * 4); });
}
void EndInlineArray(){
    xdk::SubmitInlineVertexPacket(g_inline_batch, g_state, g_im_prim,
        g_im_capture.Active() || !g_im_vertices.empty(),
        [](const auto& shader) { Set(g_state.vs, shader); }, SyncDeferred,
        [](uint32_t count) { if (diag::Perf()) TraceInlineBatch(count); }, TryNativeDrawUp);
}

bool TryInlineConstantPacket(uint32_t head,uint32_t source,uint32_t words){
    if(head&0xe000)return false;
    const uint32_t method=head&0x1ffc;
    if(method!=0x1ea4&&(method<0xb80||method>=0xc00))return false;
    if(!words&&head==method)return true;
    if(g_im_prim)throw std::invalid_argument("Split constants changed during a primitive");
    PrepareNativeReturnCentre();
    mem::BackingLease lease;
    if(words>32||!lease.Contains(source,words*4))
        throw std::invalid_argument("Unmapped split constant payload");
    if(method==0x1ea4){
        if(head!=0x41ea4||words!=1)throw std::invalid_argument("Unsupported constant load packet");
        g_inline_constants.Seek(R32(source));
    }else{
        const auto first=g_inline_constants.Plan(head,words);
        StoreVsConstants(first,words,source);
        g_inline_constants.Commit(words);
    }
    return true;
}

#if XDK_VertexShader_RecordVersion == 3925 && TEMP_RECOMP_NATIVE_INDEXED_PACKER
static void GuardIndexedStreamPrefix3925() {
    using Scope=temp_recomp::IndexedSourceCallScope;
    if(!Scope::HasPendingOutput())return;
    // The caller owns the same graphics lock as Walk. A packet or diagnostic
    // callback with effects outside the scalar state path needs real bytes.
    if(target_call3925 || g_inline_callback_active || g_im_prim || g_im_capture.Active() ||
       !g_inline_batch.Empty() || !g_inline_indices.Empty() ||
       g_source_fences.Outstanding() || g_visibility_reports.Outstanding() ||
       (g_native_return_links && g_native_return_links->Pending()) || OwnedNativeReturnPending() ||
       temp_recomp::queue_capture_sink.load(std::memory_order_acquire)) {
        Scope::MaterializeBeforeOpaqueCall();
        return;
    }
    Scope::MaterializeForAccess(kDevicePtr,4);
    Scope::MaterializeForAccess(kDevice,XDK_CDevice_Size);
    if(g_source_report)Scope::MaterializeForAccess(g_source_report,4);
    const auto end=Dev(kDevPush);
    if(!g_walk || g_walk<g_scratch_push || end<g_walk ||
       uint64_t(end)>uint64_t(g_scratch_push)+g_scratch_size) {
        Scope::MaterializeBeforeOpaqueCall();
        return;
    }
    if(end==g_walk)return;
    Scope::MaterializeForAccess(g_walk,end-g_walk);
    if(!Scope::HasPendingOutput())return;
    const bool scalar_prefix=[&] {
        const mem::BackingLease lease;
        if(!lease.Contains(g_walk,end-g_walk))return false;
        const auto& routes=xdk::SourceStateRoutes();
        return temp_recomp::IsIndexedStreamStatePrefix(g_walk,end,[](uint32_t at){return R32(at);},
            [&](uint32_t method) {
                const auto route=xdk::RouteSourceState(routes,0x40000u|method,method);
                if(route==xdk::SourceStateRoute::Raster)return true;
                gpu::DrawControls controls{};
                return route==xdk::SourceStateRoute::Pixel &&
                       !xdk::InlinePixelProgram::ProgramMethod(method) &&
                       xdk::simple::NativeField(controls,method);
            });
    }();
    if(!scalar_prefix)Scope::MaterializeBeforeOpaqueCall();
}
#endif

#if TEMP_RECOMP_OBSERVED_FENCE_3925
static void GuardIndexedKickoff3925(){
    using Scope=temp_recomp::IndexedSourceCallScope;
    if(!Scope::HasPendingOutput())return;
    if(gpu::g_extension || g_push_begin || target_call3925 || g_inline_callback_active ||
       g_im_prim || g_im_capture.Active() || !g_inline_batch.Empty() || !g_inline_indices.Empty() ||
       g_source_fences.Outstanding() || g_visibility_reports.Outstanding() ||
       (g_native_return_links && g_native_return_links->Pending()) || OwnedNativeReturnPending() ||
       temp_recomp::queue_capture_sink.load(std::memory_order_acquire) || xdk::SourceCommandTraceEnabled()){
        Scope::MaterializeBeforeOpaqueCall();
        return;
    }
    Scope::MaterializeForAccess(kDevicePtr,4);
    Scope::MaterializeForAccess(kDevice,XDK_CDevice_Size);
    if(g_source_report)Scope::MaterializeForAccess(g_source_report,4);
}

static std::vector<uint32_t> CaptureIndexedKickWords3925(uint32_t begin,uint32_t end){
    constexpr uint32_t maximum_bytes=64u<<10;
    if(!begin || end<=begin || ((begin|end)&3) || end-begin>maximum_bytes ||
       begin<g_scratch_push || uint64_t(end)>uint64_t(g_scratch_push)+g_scratch_size) return {};
    const uint32_t bytes=end-begin;
    auto* host=mem::ActiveHostWriteExclusion();
    if(!host || !host->IsBoundCovering(kernel::g_base,size_t(uint64_t(1)<<32)))return {};
    try {
        std::vector<uint32_t> words(bytes/4);
        const mem::BackingLease lease;
        if(!lease.PhysicalMappingToken(begin,bytes) ||
           temp_recomp::IndexedSourceCallScope::ReadsPendingOutput(begin,bytes))return {};
        const auto guest=temp_recomp::NativeGuestExecutionDomain().TryCapture();
        if(!guest)return {};
        const auto writes=host->TryCapture();
        if(!writes)return {};
        std::memcpy(words.data(),HostPtr(begin),bytes);
        return words;
    }catch(const std::bad_alloc&){
        return {};
    }catch(const std::system_error&){
        return {};
    }
}

static bool ApplyIndexedKickScalar3925(uint32_t head,uint32_t value){
    const auto method=head&0x1ffcu;
    if(g_source_lag&&!(head&0xe000))g_source_lag->Command(method);
    const auto route=xdk::RouteSourceState(xdk::SourceStateRoutes(),head,method);
    if(route==xdk::SourceStateRoute::Raster){
        g_inline_raster.Write(method,value);
        g_compat_simple[method/4]=value;
        return true;
    }
    return route==xdk::SourceStateRoute::Pixel && !xdk::InlinePixelProgram::ProgramMethod(method) &&
           g_inline_pixel_program.Write(g_state_data,g_compat_simple,method,value);
}

template<class Primitive,class CountWords>
static uint32_t WalkIndexedKickPrefix3925(uint32_t begin,uint32_t end,Primitive primitive,CountWords count_words){
    const auto words=CaptureIndexedKickWords3925(begin,end);
    return temp_recomp::ConsumeIndexedSubmissionPrefix(begin,words,ApplyIndexedKickScalar3925,
        [](uint32_t at,uint32_t last,const auto& read){
            return temp_recomp::RecognizeIndexedPrimitiveRun(at,last,
                [](uint32_t,uint32_t){return true;},read);
        },
        [&](uint32_t at,const temp_recomp::IndexedPrimitiveRun& run,std::span<const uint32_t> snapshot){
            primitive(run.primitive,at);
            for(unsigned i=0;i<run.packets;++i){
                const auto& packet=run.indices[i];
                const auto method=packet.head&0x1ffcu;
                const auto payload=snapshot.subspan((packet.source-begin)/4,packet.words);
                if(method==0x1800){
                    g_inline_indices.AppendPackedBytes({reinterpret_cast<const uint8_t*>(payload.data()),payload.size_bytes()});
                }else g_inline_indices.Append(payload,true);
                if(const auto serial=temp_recomp::CurrentIndexedDrawSerial())
                    g_inline_indexed_command.Append(serial,packet.source-4,method,packet.words);
                count_words(packet.words);
            }
            primitive(0,run.end-8);
        });
}
#endif

// The SDK owns traversal and packet admission. The binding supplies live
// device semantics, memory access, and the original runtime policies.
template<bool Observe>
struct SourceCommandHost {
    using BackingLease = mem::BackingLease;
    using ConstantSpan = NativeExternalConstantSpan;
    static constexpr bool kOlderPresentation = XDK_VertexShader_RecordVersion == 3925;
    static constexpr bool kShortFence = TEMP_SOURCE_DEVICE;
    static constexpr uint32_t kKernelDataBytes = mem::kKernelDataSize;
    static constexpr uint32_t kPhysicalBytes = mem::kPhysicalSize;

    NativeReturnScope& returns;
    temp_recomp::SourceGraphicsScope<Observe>& traffic;
    bool native_constants;

    static uint32_t ReadWord(uint32_t address) { return R32(address); }
    static bool CanReadDirectHeader() {
        // The command producer holds the graphics lock. The retained spans
        // can still require validation after their GPU work completes.
        return (!g_native_return_links || g_native_return_links->AllowsDirectSourceRead()) &&
            !OwnedNativeReturnHasRetainedSpans();
    }
    static void ReadReportData(uint32_t address, uint32_t bytes) { ReadNativeReportData(address, bytes); }
    static uint32_t ReadRoutingWord(uint32_t address) { return NativeReturnWord(address); }
    static void ReadReturnData(uint32_t address, uint32_t bytes) { ReadNativeReturnData(address, bytes); }
    static uint32_t PhysicalAddress(uint32_t address) { return mem::PhysicalFromVirtualInline(address); }
    static uint32_t VirtualFromPhysical(uint32_t address) { return mem::VirtualFromPhysical(address); }

    static void PrepareRoute() {
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
        temp_recomp::IndexedSourceCallScope::MaterializeForRead(mem::kContiguousBase, mem::kPhysicalSize);
#endif
    }
    bool ConsumeBorrowedConstants(const ConstantSpan& span, xdk::CommandStreamCursor& cursor) {
        return TryNativeConstantBuffer(span, cursor, traffic);
    }
    static void TraceVisibilityBoundary(uint32_t at, uint32_t end) { TraceNativeReturnBoundary(at, end); }
    static bool CloseVisibilityBeforeDrain() {
        return (VisibilityCloseBeforeDrain() || gpu::NativeVisibilityDeliveryEnabled()) &&
               !BatchedVisibilityCompletion() && g_native_return_links &&
               g_native_return_links->CopiesPending() && !g_native_return_links->Full();
    }
    static bool BatchesReturns() { return g_native_return_links && BatchedVisibilityCompletion(); }
    static bool UsesOwnedReturns() { return NativeOwnedReturnsEnabled(); }
    static void DrainLocalReturns(const char* reason) { DrainLocalNativeReturns(reason); }
    static void DrainReturns(const char* reason) { DrainNativeReturns(reason); }
#if XDK_VertexShader_RecordVersion == 3925
    static uint32_t ProbePresentation(uint32_t at, uint32_t end) {
        return TrySourcePresentation3925(at, end, !g_im_prim && g_inline_batch.Empty());
    }
#endif
    static uint32_t ProbeCallback(uint32_t at, uint32_t end) { return TryInlineGpuCallback(at, end); }
    static uint32_t ProbeFence(uint32_t at, uint32_t end) { return TryInlineSourceFence(at, end); }
    static uint32_t ProbeVisibility(uint32_t at, uint32_t end, bool close_before_drain) {
        return TryInlineVisibilityReport(at, end, close_before_drain);
    }
    uint32_t ProbeReturnPatch(uint32_t at, uint32_t end, std::optional<ConstantSpan>& borrowed) {
        return TryInlineBufferReturnPatch(at, end, native_constants ? &borrowed : nullptr);
    }

    static bool TraceEnabled() { return xdk::SourceCommandTraceEnabled(); }
    static void Trace(const char* kind, uint32_t at, uint32_t end, uint32_t word) {
        xdk::TraceSourceCommand(kind, at, end, word, Dev(XDK_CDevice_Time));
    }
    static void DumpTrace() { xdk::DumpSourceCommands(); }
    void ParseStop(uint32_t cursor, uint32_t end, uint32_t head) {
        traffic.Add(temp_recomp::SourceGraphicsMetric::ParseStops);
        Trace("parse-stop", cursor, end, head);
        if (TraceEnabled())
            LOG_FIRST(16, "source parse stop:cursor %08X end %08X head %08X time %08X",
                      cursor, end, head, Dev(XDK_CDevice_Time));
    }
    static void TraceFailureWord(uint32_t at) { LOGR("source failure word: %08X %08X", at, R32(at)); }
    void FinishReturns() { returns.Finish(); }
};

template <bool Observe>
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void ConsumeSourcePackets(uint32_t end,uint32_t stream_begin,uint32_t p,bool native_constants,
        const std::array<xdk::SourceStateRoute,2048>& state_routes,NativeReturnScope& native_returns,
        temp_recomp::SourceGraphicsScope<Observe>& traffic) {
    using Metric=temp_recomp::SourceGraphicsMetric;
    auto primitive=[&](uint32_t v, [[maybe_unused]] uint32_t source_header){
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
                const auto serial = temp_recomp::CurrentIndexedDrawSerial();
#endif
                if (v) {
                    if(!g_inline_batch.Empty())throw std::invalid_argument("Nested inline primitive");
                    PublishInlineVertexPrograms();
                    if(!g_inline_indices.Empty())throw std::invalid_argument("Nested indexed primitive");
                    g_inline_batch.Reset();g_inline_indices.Reset();
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
                    g_inline_indexed_command.Begin(serial, source_header, v);
#endif
                    g_im_prim = v;
                    g_im_capture.Reset();
                    g_im_mask = 0;
                    BeginImmediateRows();
                } else {
                    if(g_im_prim&&!g_im_vertices.empty())traffic.Add(Metric::ImmediateDraws);
                    if(!g_inline_indices.Empty()){
                        traffic.Add(Metric::ImmediateDraws);
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
                        const auto command = g_inline_indexed_command.Close(serial, source_header);
                        const auto draw = [&] { EndInlineIndexed(command); };
#else
                        const auto draw = [&] { EndInlineIndexed(); };
#endif
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
                        // Only vertex-input validation raises this dependency.
                        // It unwinds its backing lease before running the CPU producer.
                        temp_recomp::IndexedSourceCallScope::RetryReadable([&] {
                            try{draw();}catch(const NativeReturnDependency&){DrainNativeReturns("draw/resource dependency");draw();}
                        });
#else
                        try{draw();}catch(const NativeReturnDependency&){DrainNativeReturns("draw/resource dependency");draw();}
#endif
                    }
                    else if(!g_inline_batch.Empty()){DrainNativeReturns("immediate arrays");traffic.Add(Metric::ImmediateDraws);EndInlineArray();}
                    else {DrainNativeReturns("immediate primitive");EndPrimitive();}
                }
    };
#if TEMP_RECOMP_OBSERVED_FENCE_3925
    if(g_indexed_kick3925&&temp_recomp::IndexedSourceCallScope::HasPendingOutput()){
        p=WalkIndexedKickPrefix3925(p,end,primitive,[&](uint32_t words){traffic.Add(Metric::AttributeWords,words);});
        if(p!=end)temp_recomp::IndexedSourceCallScope::MaterializeBeforeOpaqueCall();
    }
#endif
    auto special_packet = [&](uint32_t& p, uint32_t end, uint32_t helper_end, bool external,
                              uint32_t envelope_head, std::optional<xdk::CommandStreamCursor>& routed) {
        if(envelope_head==0x417fcu&&!external&&!g_im_prim&&g_inline_batch.Empty()&&g_inline_indices.Empty()&&!xdk::SourceCommandTraceEnabled()){
            static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_INDEXED_PRIMITIVE_RUNS");if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;throw std::invalid_argument("TEMP_RECOMP_INDEXED_PRIMITIVE_RUNS must be0or1");}();
            if(enabled){
                std::optional<temp_recomp::IndexedPrimitiveRun>run;
                {mem::BackingLease lease;run=temp_recomp::RecognizeIndexedPrimitiveRun(p,end,[&](uint32_t at,uint32_t bytes){return lease.Contains(at,bytes)&&(!g_native_return_links||(!g_native_return_links->Overlaps(at,bytes)&&!g_native_return_links->ReportOverlaps(at,bytes)));},[](uint32_t at){return R32(at);});}
                if(run){
                    TEMP_XBE_ZONE("Native indexed primitive run");
                    if(routed)routed->Consume(2);primitive(run->primitive,p);
                    for(unsigned i=0;i<run->packets;++i){const auto&q=run->indices[i];if(routed)routed->Consume(q.words+1);ReadNativeReturnData(q.source,q.words*4);TraceInlineIndexedInputs(q.head&0x1ffc,q.words);
                        if(!AppendInlineIndices(q.head,q.source,q.words))throw std::logic_error("Recognized indexed packet changed classification");
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
                        if (const auto serial = temp_recomp::CurrentIndexedDrawSerial())
                            g_inline_indexed_command.Append(serial,q.source-4,q.head&0x1ffc,q.words);
#endif
                        traffic.Add(Metric::AttributeWords,q.words);}
                    if(routed)routed->Consume(2);primitive(0,run->end-8);traffic.Add(Metric::IndexedPrimitiveRuns);p=run->end;return true;
                }
            }
        }
        if(R32(p)==TEMP_UNIFORM_RECORD_KIND) {
            if(external)throw std::invalid_argument("Native uniform record in external source commands");
            const auto before=p;p=ConsumeNativeUniformRecord(p,end);
            if(routed)routed->Consume((p-before)/4);return true;
        }
        // vertex shader constants pushed inline (the library's Constant1Fast and the
        // engine's own writer at 0x1DF070): [0x41EA4, register + 96, (dwords << 18) | 0xB80, data...].
        // Without this the values never reach g_state.vsc and shaders that scale by
        // c97/c98 (D3D registers 1/2) collapse every vertex to the origin.
        if (R32(p) == kVscPush && p + 12 <= helper_end) {
            if(!g_inline_indices.Empty())throw std::invalid_argument("Constants changed within an indexed primitive");
            ReadNativeReturnData(p,12);
            uint32_t reg = R32(p + 4), hdr = R32(p + 8), n = hdr >> 18;
            if ((hdr & 0x1FFC) == kVscMethod && p + 12 + n * 4 <= end) {
                if(external){mem::BackingLease lease;if(!lease.Contains(p,12+n*4))throw std::invalid_argument("Unmapped routed shader constants");}
                if(routed)routed->Consume(3+n);
                traffic.ConstantPacket(n);
                ReadNativeReturnData(p+12,n*4);
                PrepareNativeReturnCentre();
                StoreVsConstants(reg, n, p + 12);
                g_inline_constants.Observe(reg,n);
                TEMP_XBE_CONSTANT_CONSUME(p+8,hdr,n,external?1u:0u);
                p += 12 + n * 4;
                return true;
            }
        }
        return false;
    };
    xdk::SourceStateEffects state_effects{state_routes, g_state_data, g_compat_simple,
        g_inline_surface_clip, g_inline_window_clip, g_inline_clear, g_inline_fog,
        g_inline_specular, g_viewport_origin3925, g_inline_raster, g_inline_pixel_program,
        g_inline_textures, g_inline_vertex_inputs};
    auto execute_methods = [&](xdk::MethodPacket packet, uint32_t p, bool external) {
        const uint32_t head = packet.header, method = packet.Method(), n = packet.WordCount();
        bool repeats_format=false;
        if(!(head&0xe000)&&n&&method<=0x208&&packet.MethodAt(n-1)>=0x208){
            const uint32_t at=(head&0x40000000u)?n-1:(0x208-method)/4,word=R32(p+at*4);
            repeats_format=g_raw_color_format_known&&word==g_raw_color_format_word;
            g_raw_color_format_word=word;g_raw_color_format_known=true;
        }
        // Unrelated method readers have no effects. Avoid their out-of-line
        // probes;matching methods still use the original complete validation.
        if((method==0x1ea4||(method>=0xb80&&method<0xc00))&&TryInlineConstantPacket(head,p,n)){if(method!=0x1ea4){traffic.ConstantPacket(n);TEMP_XBE_CONSTANT_CONSUME(p-4,head,n,external?1u:0u);}return;}
        if(method==0x1800||method==0x1808||method==0x1810){
            TraceInlineIndexedInputs(method,n);
            if(AppendInlineIndices(head,p,n)){
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
                if (const auto serial = temp_recomp::CurrentIndexedDrawSerial())
                    g_inline_indexed_command.Append(serial,external?0:p-4,method,n);
#endif
                traffic.Add(Metric::AttributeWords,n);return;
            }
        }
        if(!g_inline_indices.Empty()&&(method==0x1818||(method>=0x1500&&method<0x1528)||(method>=0x1880&&method<0x1b00)))
            throw std::invalid_argument("Mixed indexed/immediate attributes are unsupported");
        if((method==0x1e94||method==0x1e98||method==0x1ea0)&&TryInlineVertexSelectionPacket(head,p,n)){return;}
        if((method==0x1e9c||method==0xb00)&&TryInlineVertexProgramPacket(head,p,n)){return;}
        if(method==0x1818&&(head&0x40000000||n==1)){
            AppendInlineArray(p,n);traffic.Add(Metric::AttributeWords,n);return;
        }
        if(NativeVertexAttributePacket<Observe>(head,p,n)) {
            traffic.Add(Metric::AttributeWords,n);
            return;
        }
#if XDK_VertexShader_RecordVersion == 3925
        if(TryCpuTargetBinding3925(head,p,n,g_im_prim!=0||!g_inline_batch.Empty())){return;}
#elif TEMP_LATER_SOURCE_DEVICE
        if(TryCpuTargetBinding4134(head,p,n,g_im_prim!=0||!g_inline_batch.Empty())){return;}
#endif
        if (TryApplyInlineSurfacePair(head, p, false)) {return;}
        // Only complete incrementing raw array-state ranges can bypass the
        // general word router. All backing/dependency checks already ran above.
        // Active primitives and command tracing keep their exact original path.
        if(n>1&&method>=0x1720&&method<0x17a0&&!g_im_prim&&!xdk::SourceCommandTraceEnabled()&&
           g_inline_vertex_inputs.WritePacket(head,{static_cast<const uint8_t*>(HostPtr(p)),size_t(n)*4})){
            return;
        }
        for (uint32_t i = 0; i < n; i++, p += 4) {
            uint32_t m = packet.MethodAt(i), v = R32(p);
            float f, *a = g_im_attr;
            bool last = true;  // the slot's last component
            std::memcpy(&f, &v, 4);
            if(xdk::SourceCommandTraceEnabled()&&!(head&0xe000)){
                if(m>=0x1720&&m<0x1760)g_trace_vertex_offsets[(m-0x1720)/4]=v;
                if(m>=0x1760&&m<0x17a0)g_trace_vertex_formats[(m-0x1760)/4]=v;
            }
            if((head&0xe000)==0x4000){
                if(m==0)g_buffer_copy_operation=0;
                else if(m==0x2fc)g_buffer_copy_operation=v;
            }
            if((head&0xe000)==0x6000){
                if(m==0){g_buffer_copy_format=0;g_buffer_copy_pitch=0;}
                else if(m==0x300)g_buffer_copy_format=v;
                else if(m==0x304)g_buffer_copy_pitch=v;
            }
#if TEMP_SOURCE_DEVICE
            if(!(head&0xe000)&&xdk::InlineTextureCoordinateState::Method(m))
                g_inline_texcoords.Write(m,v);
            if(!(head&0xe000)&&xdk::InlineLightingState::Method(m))g_inline_lighting.Write(m,v);
            if(!(head&0xe000)&&(m==0xa20||m==0xa24))AliasViewportOffset3925(m,v);
#endif
            if(g_source_lag&&!(head&0xe000))g_source_lag->Command(m);
            if(m==0x0194)g_raw_color_dma_changed=true;
            if(!(head&0xe000)&&m>=0x0200&&m<=0x020c){
                if(m==0x20c||(m==0x208&&!repeats_format))g_raw_color_layout_changed=true;
                if(m==0x208)xdk::PublishSurfaceSamples(g_state_data,xdk::SurfaceSampleScale(v));
                static const bool trace_layout=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_COMMANDS");return v&&std::strcmp(v,"1")==0;}();
                static unsigned layout_traces=0;
                if(trace_layout&&layout_traces++<32)LOGR("inline surface layout: method %04X value %08X",m,v);
            }
            if (state_effects.Write<TEMP_SOURCE_DEVICE>(
                    head, m, v, g_im_prim != 0, SubmitInlineClear, xdk::SourceCommandTraceEnabled))
                continue;
            if(m==0x0210){
                if(PrepareNativeSurfaceBoundary("color retarget")){
                    if(g_state.rt.header)ReadNativeReturnData(g_state.rt.header,20);
                    if(g_state.zs.header)ReadNativeReturnData(g_state.zs.header,20);
                }
                RetargetInlineColorOffset(v);continue;
            }
            if (m == 0x17FC) {  // begin/end, 0 ends
                primitive(v,!external&&head==0x417fcu?p-4:0);
                continue;
            } else if(m>=0x181c&&m<0x1828){
                // Raw viewing vector from an unreplaced producer;native APIs bypass these words.
                Set(g_state.psc[0][(m-0x181c)/4],f);
                continue;
            } else if (m >= 0x1880 && m < 0x1900) {  // 2 floats, z = 0 and w = 1
                a += (m - 0x1880) / 8 * 4;
                last = (m - 0x1880) / 4 & 1;
                a[last] = f;
                a[2] = 0;
                a[3] = 1;
            } else if (m >= 0x1900 && m < 0x1940) {  // signed pair, z = 0 and w = 1
                const uint32_t slot=(m-0x1900)/4;
                a+=slot*4;
                temp_recomp::WriteVertexSint16x2(g_im_attr,slot,v);
            } else if (m >= 0x1940 && m < 0x1980) {  // 4 bytes
                a += (m - 0x1940) / 4 * 4;
                for (int c = 0; c < 4; c++) a[c] = (v >> c * 8 & 0xFF) / 255.0f;
            } else if (m >= 0x1980 && m < 0x1A00) {  // signed XY or ZW, preserving the other half
                const uint32_t part=(m-0x1980)/4,slot=part/2;
                a+=slot*4;last=part&1;
                temp_recomp::WriteVertexSint16x4Half(g_im_attr,slot,part&1,v);
            } else if (m >= 0x1A00 && m < 0x1B00) {  // 4 floats
                a += (m - 0x1A00) / 16 * 4;
                last = ((m - 0x1A00) / 4 & 3) == 3;
                a[(m - 0x1A00) / 4 & 3] = f;
            } else if (m >= 0x1500 && m < 0x150C) {  // position, 3 floats and w = 1
                last = m == 0x1508;
                a[(m - 0x1500) / 4] = f;
                a[3] = 1;
            } else if (m >= 0x1518 && m < 0x1528) {  // position, 4 floats
                last = m == 0x1524;
                a[(m - 0x1518) / 4] = f;
            } else {
                traffic.Add(Metric::UnknownWords);
                static std::unordered_set<uint32_t> seen;
                if (seen.insert(m).second) {
                    static const bool trace=[] {const char*value=std::getenv("TEMP_RECOMP_TRACE_COMMANDS");return value&&std::strcmp(value,"1")==0;}();
                    // Only the first occurrence of each method is emitted. No
                    // repeated payload dump or image capture in this diagnostic.
                    if(trace)LOGR("command trace: dropped method %04X head %08X count %u value %08X cursor %08X primitive %u shader %08X vertex_bytes %u",m,head,n,v,p,g_im_prim,g_state.vs_handle,VertexBytes());
                    else LOGI("d3d: Walk drops method %04X (head %08X, %u values)",m,head,n);
                }
                continue;
            }
            traffic.Add(Metric::AttributeWords);
            g_indexed_carryover.Invalidate(uint16_t(1u<<((a-g_im_attr)/4)));
            if (!g_im_prim) continue;
            g_im_mask |= 1u << (a - g_im_attr) / 4;
            if (a == g_im_attr && last) AppendImmediateVertex();
        }
    };
    SourceCommandHost<Observe> host{native_returns, traffic, native_constants};
    xdk::ConsumeSourceCommandStream(host, {stream_begin, end, g_scratch_push, g_scratch_size},
                                    p, special_packet, execute_methods);
}

template <bool Observe>
#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void WalkPackets(uint32_t end) {
    xdk::TraceSourceCommand("walk",g_walk,end,Dev(kDevPush),Dev(XDK_CDevice_Time));
    if (!g_walk || end < g_walk || end > g_scratch_push + g_scratch_size) return;
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    temp_recomp::IndexedSourceCallScope::MaterializeForRead(g_walk, end - g_walk);
#endif
    const auto&state_routes=xdk::SourceStateRoutes();
    TEMP_XBE_ZONE("Native source command processing");
    using Metric=temp_recomp::SourceGraphicsMetric;
    temp_recomp::SourceGraphicsScope<Observe> traffic(end>g_walk);
    traffic.Add(Metric::Walks);
    traffic.Add(Metric::OfferedWords,(end-g_walk)/4);
    NativeReturnScope native_returns;
    const uint32_t stream_begin=g_walk;
    const bool native_constants=g_native_constant_buffers_enabled.load(std::memory_order_acquire);
    const uint32_t first=g_walk;
    if(first+4<=end){
        struct Walking{bool previous=g_source_walking;Walking(){g_source_walking=true;}~Walking(){g_source_walking=previous;}}walking;
        ConsumeSourcePackets(end,stream_begin,first,native_constants,state_routes,native_returns,traffic);
    }else
        native_returns.Finish();
    if(g_source_lag){
#if TEMP_RECOMP_OBSERVED_FENCE_3925
        // The tables the walker-submitted draws read, as SyncDeferred sees them.
        temp_recomp::IndexedSourceCallScope::MaterializeForAccess(kRenderState+82*4,62*4);
        temp_recomp::IndexedSourceCallScope::MaterializeForAccess(kTextureState,4*kStageStates*4);
#endif
        g_source_lag->WalkEnd(SourceLagWord);
    }
    const uint32_t submitted_end=end;
    xdk::TraceSourceCommand("walk-end",g_walk,submitted_end,0,Dev(XDK_CDevice_Time));
    g_walk = submitted_end;
}
void Walk(uint32_t end) {temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::Walk,end);
    if(g_inline_callback_active)throw std::logic_error("Nested GPU submission from an inline callback");
    if(g_im_capture.Active()&&end!=g_walk)throw std::runtime_error("Source packets cannot extend a compact native primitive");
    if(diag::Perf())WalkPackets<true>(end);
    else WalkPackets<false>(end);
    PollNativeSourceFences();
}

}  // namespace

void ConfigureDynamicRows(){
    struct Guard{unsigned fp=_mm_getcsr();~Guard(){_mm_setcsr(fp);}}guard;
    const char*enabled=std::getenv("TEMP_RECOMP_DYNAMIC_ROWS");
    const char*path=std::getenv("TEMP_RECOMP_DYNAMIC_ROWS_CONTROL");
    const bool requested=enabled&&std::strcmp(enabled,"1")==0;
    if(requested||(path&&*path)){
        if(std::getenv("TEMP_RECOMP_UNIFORM_RECORD_DIR")||NativePrimitivesEnabled())
            throw std::invalid_argument("Dynamic rows comparison cannot combine raw upload capture or native primitive scopes");
    }
    if(path&&*path&&!g_dynamic_rows_control)g_dynamic_rows_control=std::make_unique<temp_recomp::InlineConstantControl>(
        requested?temp_recomp::InlineConstantPolicy::NativeRequired:temp_recomp::InlineConstantPolicy::Reference,std::filesystem::path(path));
    g_dynamic_rows_requested=g_dynamic_rows_control?g_dynamic_rows_control->Current()==temp_recomp::InlineConstantPolicy::NativeRequired:requested;
}
void PollDynamicRows(){
    if(!g_dynamic_rows_control||g_im_prim||g_push_begin)return;
    struct Guard{unsigned fp=_mm_getcsr();~Guard(){_mm_setcsr(fp);}}guard;
    const auto changed=g_dynamic_rows_control->Poll();if(!changed)return;
    LOGR("dynamic rows storage: policy %s draws %llu peak_capacity_bytes %llu",g_dynamic_rows_requested?"required":"reference",
        (unsigned long long)g_dynamic_rows_draws,(unsigned long long)g_dynamic_rows_peak);
    g_dynamic_rows_requested=*changed==temp_recomp::InlineConstantPolicy::NativeRequired;
    g_dynamic_rows_active=false;g_dynamic_rows_draws=0;g_dynamic_rows_peak=0;
    std::vector<float>().swap(g_im_vertices);std::vector<float>().swap(g_im_packed);
    LOGR("dynamic rows comparison policy: %s",temp_recomp::InlineConstantPolicyName(*changed));
}
NativePresentationSetup::NativePresentationSetup(uint32_t device,uint32_t cursor,uint32_t stack,uint32_t count_offset):lock_(g_lock) {temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::Presentation,cursor);
    auto reject=[] {throw std::runtime_error("Native presentation setup is unsupported; packet writer disabled");};
    if(!g_backend||gpu::g_extension||g_push_begin||device!=kDevice||kDevPush!=0||kDevThreshold!=4||
       !temp_recomp::InlineSpan(device,XDK_CDevice_Size)||
       count_offset>XDK_CDevice_Size||XDK_CDevice_Size-count_offset<4)reject();
    const temp_recomp::PresentationSetupRequest request{
        device,XDK_CDevice_Size,count_offset,R32(device+count_offset),g_buffer_count,
        cursor,Dev(kDevThreshold),g_walk,g_scratch_push,g_scratch_size,stack};
    auto plan=temp_recomp::PlanPresentationSetup(request,[](uint32_t a,uint32_t n){
        return temp_recomp::Normalize64MiBAddressSpan(a,n,[](uint32_t va){return mem::PhysicalFromVirtualInline(va);});
    });
    if(!plan||Dev(kDevPush)!=cursor)reject();
    // Preserve every older effect before consuming only this opaque reservation.
    if(g_walk!=cursor)Walk(cursor);
    if(g_walk!=cursor||Dev(kDevPush)!=cursor||R32(device+count_offset)!=plan->buffers)reject();
    // Native CreateDevice/Swap already own the 0/1 front/back sequence and its
    // buffers. The recognized bootstrap must agree; no hardware setup is sent.
    SetDev(kDevPush,plan->end);g_walk=plan->end;
    if(diag::Perf())LOGR("native presentation setup: buffers %u;source packet stores omitted",plan->buffers);
}
}  // namespace d3d

HLE_STDCALL(D3DDevice_DrawVerticesUP, 4) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    HleScope hle;
    Walk(Dev(kDevPush));CommitRequestedFog(ctx);
    DrawUp(a[0], a[1], HostPtr(a[2]), a[3],false);
    return 0;
}

// BeginPush(dwords) hands out room for raw hardware commands, EndPush(end) runs what the title wrote there:
// a primitive between two begin/end writes with its vertices inline, any other method as a simple state.
HLE_STDCALL(D3DDevice_BeginPush, 1) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    g_push_begin = ScratchPush(a[0] * 4);
    return g_push_begin;
}


// Bound only through the scanner's complete shape/dependency recognition.
// Unwritten command bytes are opaque scratch storage. Preserve reservation and
// guest ABI bookkeeping, but publish values directly and advance the consumed
// cursor across that reserved area so no hardware packet is generated/decoded.
template<uint32_t KnownFirst=0,uint32_t KnownWords=0,uint32_t KnownDelta=0,bool WordsOnly=false>
bool TryNativeInlineConstantWriter(X86Context& ctx,uint32_t refill_return_pc=0,uint32_t large_return_pc=0,const temp_recomp::InlineConstantStackSource* stack_source=nullptr) {
    if(!g_backend || gpu::g_extension || g_push_begin) return false;
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::UniformNative,ctx.eax);
    const uint32_t stack=ctx.esp;
    if(stack<0x1000c || uint64_t(stack)+12>UINT32_MAX) return false;
    if(stack_source && !temp_recomp::MatchesInlineConstantStackSource(*stack_source,stack,
        R32(stack),R32(stack+4)+96u,ctx.eax,R32(stack+8)))return false;
    if constexpr(KnownWords && !WordsOnly) {
        static_assert(KnownFirst<kVscCount && !(KnownWords&3) && KnownWords<=124 && KnownDelta>=12 && KnownDelta+uint64_t(KnownWords)*4<=65536);
        if(!temp_recomp::InlineSpan(stack,KnownDelta+KnownWords*4) || ctx.eax!=KnownWords ||
           R32(stack+4)+96u!=KnownFirst || R32(stack+8)!=stack+KnownDelta)return false;
    }
    if constexpr(WordsOnly) {static_assert(KnownWords && !(KnownWords&3) && KnownWords<=124);if(ctx.eax!=KnownWords)return false;}
    temp_recomp::InlineConstantRequest request{
        KnownWords&&!WordsOnly?KnownFirst:R32(stack+4)+96u,KnownWords?KnownWords:ctx.eax,
        KnownWords&&!WordsOnly?stack+KnownDelta:R32(stack+8),stack,Dev(kDevPush),Dev(kDevThreshold),
        g_walk,g_scratch_push,g_scratch_size,kDevice,XDK_CDevice_Size,ctx.df!=0};
    const auto canonical=[](uint32_t address){return mem::PhysicalFromVirtualInline(address);};
    auto plan=stack_source?temp_recomp::PlanStackSourceConstantUpdate(request,kVscCount,stack_source->delta,canonical):
        temp_recomp::PlanInlineConstantUpdate(request,kVscCount,canonical);
    bool rewind=false;
    // With fully consumed scratch, MakeSpace has no pending work to drain and
    // its no-allocation rewind preserves an ordinary open immediate primitive.
    // PlanInlineConstantRewind still requires that exact consumed arena/layout.
    if(!plan && refill_return_pc) {
        plan=temp_recomp::PlanInlineConstantRewind(request,kVscCount,refill_return_pc,
            [](uint32_t address){return mem::PhysicalFromVirtualInline(address);});
        rewind=bool(plan);

            // An admitted small upload can be the first call after older source
            // writers filled the arena. Prove the same no-allocation rewind
            // before draining; then recheck actual ownership and arguments.
            if(!plan && request.read_cursor>=request.scratch && request.read_cursor<request.cursor && !(request.read_cursor&3)) {
                auto consumed=request;consumed.read_cursor=consumed.cursor;
                if(temp_recomp::PlanInlineConstantRewind(consumed,kVscCount,refill_return_pc,
                    [](uint32_t address){return mem::PhysicalFromVirtualInline(address);})) {
                    if(!temp_recomp::CompleteQueuedGraphicsPrefix(request.read_cursor,request.cursor,kVscCount,kVscPush,kVscMethod,[](uint32_t a){return R32(a);}))return false;
                    Walk(request.cursor);
                    if(g_walk==request.cursor && Dev(kDevPush)==request.cursor && Dev(kDevThreshold)==request.threshold &&
                       g_scratch_push==request.scratch && g_scratch_size==request.scratch_bytes && ctx.esp==stack &&
                       ctx.eax==request.words && R32(stack+4)+96u==request.first && R32(stack+8)==request.source) {
                        consumed.read_cursor=g_walk;
                        plan=temp_recomp::PlanInlineConstantRewind(consumed,kVscCount,refill_return_pc,
                            [](uint32_t address){return mem::PhysicalFromVirtualInline(address);});
                        rewind=bool(plan);
                    }
                }
            }

    }
    bool large=false;
    if(!plan && large_return_pc && kDevPush==0 && kDevThreshold==4 && R32(kDevicePtr)==kDevice) {
        plan=temp_recomp::PlanInlineConstantLarge(request,kVscCount,kDevicePtr,large_return_pc,
            [](uint32_t address){return mem::PhysicalFromVirtualInline(address);});
        large=bool(plan);
    }
    if(!plan) return false;
    if(!rewind) {
        // An empty drain changes only diagnostic counters; pending effects still drain.
        if (g_walk != plan->cursor) Walk(plan->cursor);
        if(g_walk!=plan->cursor || Dev(kDevPush)!=plan->cursor) return false;
        if(large && (R32(kDevicePtr)!=kDevice || Dev(kDevThreshold)!=request.threshold))return false;
    }
    W32(stack-4,ctx.ebx);W32(stack-8,ctx.esi);W32(stack-12,ctx.edi);
    if(large) {
        // Preserve both original call frames even though no packet is emitted.
        W32(stack-16,request.words+3);W32(stack-20,large_return_pc);W32(stack-24,request.words);
    }
    if(rewind) {
        // Original small-writer refill saves this extra return address. Its
        // fully consumed, already allocated ScratchPush needs only a rewind.
        W32(stack-16,refill_return_pc);
        SetDev(kDevPush,plan->cursor);
        SetDev(kDevThreshold,g_scratch_push+g_scratch_size-0x1000);
        g_walk=plan->cursor;
    }
    // Known stack sites retain the same runtime admission/alias/ordering guards.
    // Compile-time payload/range facts remove generic copy/centering dispatch.
    const uint32_t first=KnownWords&&!WordsOnly?KnownFirst:plan->first;
    const uint32_t words=KnownWords?KnownWords:plan->words;
    const uint32_t source=KnownWords&&!WordsOnly?stack+KnownDelta:plan->source;
    if(words==4) {
        Load(g_state.vsc[first],source);
        CentreVsConstant(first);
    } else {
        const auto* destination=&g_state.vsc[first];
        const size_t bytes=size_t(words)*sizeof(uint32_t);
        std::memcpy(const_cast<std::array<float,4>*>(destination),HostPtr(source),bytes);
        g_state.Mark(destination,bytes);
        // Only these two registers have a centering fixup. The admitted
        // range cannot wrap;keep their original ascending arithmetic order.
        const uint32_t count=words/4;
        if(first<=kVscFoldOffset&&kVscFoldOffset-first<count)CentreVsConstant(kVscFoldOffset);
        if(first<=kVscScreen&&kVscScreen-first<count)CentreVsConstant(kVscScreen);
    }
    SetDev(kDevPush,plan->end);
    g_walk=plan->end;
    ctx.ecx=0;ctx.edx=plan->end;
    Return(ctx,plan->cursor+12,0);
    if(diag::Perf()) {
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantCalls);
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantVectors,plan->words/4);
        if(rewind)temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::InlineNativeRewinds);
        if(large)temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::InlineNativeLargeCalls);
    }
    return true;
}

namespace d3d {
std::atomic<bool> g_native_stack_uniform_direct24_enabled{false};
bool NativeStackUniformDirect24Selection(const char*value) {
    if(!value||!*value||!std::strcmp(value,"0")||!std::strcmp(value,"reference"))return false;
    if(!std::strcmp(value,"1")||!std::strcmp(value,"required"))return true;
    throw std::invalid_argument("TEMP_RECOMP_NATIVE_STACK_DIRECT24 accepts reference/0 or required/1");
}
void InitializeNativeStackUniformDirect24() {
    const bool enabled=NativeStackUniformDirect24Selection(std::getenv("TEMP_RECOMP_NATIVE_STACK_DIRECT24"));
    const bool library24=temp_recomp::ParseInlineConstantPolicy(std::getenv("TEMP_RECOMP_INLINE_CONSTANTS"))==temp_recomp::InlineConstantPolicy::Native24Required;
    if(library24) {
        (void)temp_recomp::RuntimeInlineConstantControl(); // Reject mutable comparison selection.
        if(enabled || NativePreparationsEnabled() || temp_recomp::UniformRecordsEnabled() || temp_recomp::StackUniformsEnabled())
            throw std::invalid_argument("Native24 library updates require other uniform/preparation experiments disabled");
#if !HAS_TEMP_InlineVertexConstantWriter
        throw std::invalid_argument("Native24 library writer is not automatically recognized in this image");
#endif
    }
    if(enabled && (NativePreparationsEnabled() || temp_recomp::UniformRecordsEnabled() || temp_recomp::StackUniformsEnabled()))
        throw std::invalid_argument("Compiler-bound direct24 requires preparations and other uniform experiments disabled");
#if HAS_TEMP_InlineVertexConstantWriter && IMAGE_NATIVE_STACK_UNIFORM_WRITER
    constexpr size_t count=[] {size_t n=0;for(const auto&s:image_native_stack_uniform_sites)if(s.words==24)++n;return n;}();
    if(enabled&&!count)throw std::invalid_argument("No automatically proven direct24 stack uniform sites in this image");
#else
    if(enabled)throw std::invalid_argument("Compiler-bound direct24 metadata is unavailable in this image");
#endif
    g_native_stack_uniform_direct24_enabled.store(enabled,std::memory_order_release);
    LOGI("native compiler-bound direct24 stack uniforms: %s",enabled?"enabled":"reference");
}
#if HAS_TEMP_InlineVertexConstantWriter && IMAGE_NATIVE_STACK_UNIFORM_WRITER
template<size_t Index>static void PublishDirect24StackUniform(X86Context&ctx,uint8_t*) {
    constexpr auto site=image_native_stack_uniform_sites[Index];static_assert(site.words==24);
    if(!TryNativeInlineConstantWriter<site.first,site.words,site.source_delta>(ctx,
        IMAGE_NATIVE_STACK_UNIFORM_WRITER+temp_recomp::InlineConstantWriter::make_space_return_offset)) {
        std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
        LOGR("native direct24 rejected: first %u words %u source %08X expected %08X stack %08X df %u push %08X walk %08X threshold %08X scratch %08X size %08X",
            R32(ctx.esp+4)+96u,ctx.eax,R32(ctx.esp+8),ctx.esp+site.source_delta,ctx.esp,unsigned(ctx.df),
            Dev(kDevPush),g_walk,Dev(kDevThreshold),g_scratch_push,g_scratch_size);
        throw std::runtime_error("Compiler-bound direct24 contract rejected; original writer disabled at this site");
    }
    static logx::OnceNotice announced;
    if(announced.Claim())LOGI("native compiler-bound direct24 active: call %08X;no packet or record payload stores",site.call);
}
using Direct24StackProducer=void(*)(X86Context&,uint8_t*);
template<size_t Index>static constexpr Direct24StackProducer Direct24StackBinding() {
    if constexpr(image_native_stack_uniform_sites[Index].words==24)return &PublishDirect24StackUniform<Index>;
    else return nullptr;
}
template<size_t...Index>static constexpr auto Direct24StackBindings(std::index_sequence<Index...>) {
    return std::array<Direct24StackProducer,sizeof...(Index)>{{Direct24StackBinding<Index>()...}};
}
#endif
void NativeStackUniformDirect24(X86Context&ctx,uint8_t*base,uint32_t index) {
    auto reject=[] {throw std::runtime_error("Compiler-bound direct24 entry rejected; original writer disabled");};
    if(!NativeStackUniformDirect24Enabled() || base!=mem::Base() || ctx.esp<0x1000c ||
       !temp_recomp::InlineSpan(ctx.esp,12))reject();
#if HAS_TEMP_InlineVertexConstantWriter && IMAGE_NATIVE_STACK_UNIFORM_WRITER
    static constexpr auto bindings=Direct24StackBindings(std::make_index_sequence<image_native_stack_uniform_sites.size()>{});
    if(index>=bindings.size() || !bindings[index] || R32(ctx.esp)!=image_native_stack_uniform_sites[index].return_pc)reject();
    bindings[index](ctx,base);
#else
    (void)index;reject();
#endif
}
} // namespace d3d

namespace d3d {
std::atomic<bool> g_native_stack_source_enabled{false};
static std::atomic<temp_recomp::NativeSourceComparison*> g_native_stack_source_comparison{nullptr};
bool NativeStackSourceSelection(const char* value) {
    if(!value||!*value||!std::strcmp(value,"0")||!std::strcmp(value,"reference"))return false;
    if(!std::strcmp(value,"1")||!std::strcmp(value,"required"))return true;
    throw std::invalid_argument("TEMP_RECOMP_NATIVE_STACK_SOURCE accepts reference/0 or required/1");
}
static temp_recomp::NativeSourceComparison* NativeStackSourceComparisonOwner(){
    static const auto owner=[]()->std::unique_ptr<temp_recomp::NativeSourceComparison>{
        const char*path=std::getenv("TEMP_RECOMP_NATIVE_STACK_SOURCE_CONTROL");
        if(!path||!*path)return {};
        return std::make_unique<temp_recomp::NativeSourceComparison>(NativeStackSourceSelection(std::getenv("TEMP_RECOMP_NATIVE_STACK_SOURCE")),std::filesystem::path(path),g_lock);
    }();return owner.get();
}
static void ValidateNativeStackSourceComparison(){
    for(const char*key:{"TEMP_RECOMP_NATIVE_PREPARATION_CONTROL","TEMP_RECOMP_NATIVE_PRIMITIVE_COMPACT_CONTROL",
        "TEMP_RECOMP_NATIVE_UNIFORM_CONTROL","TEMP_RECOMP_NATIVE_STACK_UNIFORM_CONTROL","TEMP_RECOMP_SAMPLER_TABLE_CONTROL"}){
        const char*value=std::getenv(key);if(value&&*value)throw std::invalid_argument("Native stack-source comparison cannot combine mutable graphics selectors");
    }
    const char*primitive=std::getenv("TEMP_RECOMP_NATIVE_PRIMITIVES");
    if(primitive&&!std::strcmp(primitive,"1"))throw std::invalid_argument("Native stack-source comparison requires primitive scopes disabled");
}
void InitializeNativeStackSource() {
    auto*comparison=NativeStackSourceComparisonOwner();
    const bool enabled=NativeStackSourceSelection(std::getenv("TEMP_RECOMP_NATIVE_STACK_SOURCE"))||comparison;
    if(comparison)ValidateNativeStackSourceComparison();
    const auto inline_policy=temp_recomp::ParseInlineConstantPolicy(std::getenv("TEMP_RECOMP_INLINE_CONSTANTS"));
    const bool fixed_native_policy=!comparison && inline_policy==temp_recomp::InlineConstantPolicy::NativeRequired;
    if(enabled && (NativeStackUniformDirect24Enabled() || NativePreparationsEnabled() ||
       temp_recomp::UniformRecordsEnabled() || temp_recomp::StackUniformsEnabled() ||
       std::getenv("TEMP_RECOMP_INLINE_CONSTANT_CONTROL") ||
       (inline_policy!=temp_recomp::InlineConstantPolicy::Reference && !fixed_native_policy)))
        throw std::invalid_argument("Dynamic stack-source publication requires other uniform/preparation experiments disabled");
#if HAS_TEMP_InlineVertexConstantWriter && IMAGE_NATIVE_STACK_SOURCE_WRITER
    if(enabled && image_native_stack_source_sites.empty())
        throw std::invalid_argument("No automatically proven dynamic stack-source calls in this image");
#else
    if(enabled)throw std::invalid_argument("Dynamic stack-source metadata is unavailable in this image");
#endif
    g_native_stack_source_comparison.store(comparison,std::memory_order_release);
    g_native_stack_source_enabled.store(enabled,std::memory_order_release);
    if(comparison)LOGR("native stack-source comparison initialized: %s",comparison->Native()?"required":"reference");
    LOGI("native compiler-bound dynamic stack-source uniforms: %s",enabled?"enabled":"reference");
}
#if HAS_TEMP_InlineVertexConstantWriter && IMAGE_NATIVE_STACK_SOURCE_WRITER
template<size_t Index>static void PublishNativeStackSource(X86Context&ctx) {
    constexpr auto site=image_native_stack_source_sites[Index];
    static constexpr temp_recomp::InlineConstantStackSource fact{site.return_pc,site.source_delta,site.first,site.words};
    constexpr uint32_t refill=IMAGE_NATIVE_STACK_SOURCE_WRITER+temp_recomp::InlineConstantWriter::make_space_return_offset;
    bool published;
    // Static metadata removes repeated optional-fact decoding, while actual
    // dynamic arguments still pass all checks under the common writer's lock.
    if constexpr(site.words && *site.words && !(*site.words&3) && *site.words<=124)
        published=TryNativeInlineConstantWriter<0,*site.words,0,true>(ctx,refill,0,&fact);
    else if(ctx.eax==12)published=TryNativeInlineConstantWriter<0,12,0,true>(ctx,refill,0,&fact);
    else if(ctx.eax==24)published=TryNativeInlineConstantWriter<0,24,0,true>(ctx,refill,0,&fact);
    else published=TryNativeInlineConstantWriter(ctx,refill,0,&fact);
    if(!published)throw std::runtime_error("Compiler-bound dynamic stack-source contract rejected; original writer disabled at this site");
}
using NativeStackSourceProducer=void(*)(X86Context&);
template<size_t...Index>static constexpr auto NativeStackSourceBindings(std::index_sequence<Index...>){
    return std::array<NativeStackSourceProducer,sizeof...(Index)>{{&PublishNativeStackSource<Index>...}};
}
#endif
#if HAS_TEMP_InlineVertexConstantWriter
X86_EXTERN_FUNC(GUEST(TEMP_InlineVertexConstantWriter));
#endif
void NativeStackSource(X86Context&ctx,uint8_t*base,uint32_t index) {
    auto reject=[] {throw std::runtime_error("Compiler-bound dynamic stack-source entry rejected; original writer disabled");};
    if(!NativeStackSourceEnabled() || base!=mem::Base())reject();
#if HAS_TEMP_InlineVertexConstantWriter && IMAGE_NATIVE_STACK_SOURCE_WRITER
    static constexpr auto bindings=NativeStackSourceBindings(std::make_index_sequence<image_native_stack_source_sites.size()>{});
    if(index>=bindings.size())reject();
    if(auto*comparison=g_native_stack_source_comparison.load(std::memory_order_acquire)){
        // Selection stays enabled for the entire comparison. Both explicit
        // policies enter this boundary,so no off-frame flip can strand a call.
        auto call=comparison->Enter(temp_recomp::NativeSourceThreadToken());
        const uint32_t stack=ctx.esp,words=ctx.eax;const auto&site=image_native_stack_source_sites[index];
        if(stack<0x1000c||!temp_recomp::InlineSpan(stack,12))reject();
        const temp_recomp::InlineConstantStackSource fact{site.return_pc,site.source_delta,site.first,site.words};
        const uint32_t first=R32(stack+4)+96u;
        if(ctx.df||first>=kVscCount||words/4>kVscCount-first||
           !temp_recomp::MatchesInlineConstantStackSource(fact,stack,R32(stack),first,words,R32(stack+8)))reject();
        if(call.Native())bindings[index](ctx);
        else GUEST(TEMP_InlineVertexConstantWriter)(ctx,base);
        call.Complete(words);return;
    }
    bindings[index](ctx);
#else
    (void)index;reject();
#endif
}
} // namespace d3d

namespace d3d {
void PollNativeStackSourceComparison(){
    auto*comparison=g_native_stack_source_comparison.load(std::memory_order_acquire);if(!comparison)return;
    struct PreserveFp{uint32_t csr=_mm_getcsr();~PreserveFp(){_mm_setcsr(csr);}}preserve;
    // Swap owns the graphics lock and has already drained the previous prefix.
    const auto token=temp_recomp::NativeSourceThreadToken();
    const bool idle=!g_push_begin&&!g_im_prim&&!g_im_capture.Planned()&&g_walk==Dev(kDevPush)&&
        !NativePreparationScope::Current()&&!NativePrimitiveScope::Current()&&!NativeGatherPrimitiveScope::Current();
    const auto changed=comparison->Poll(token,idle,[](bool){ValidateNativeStackSourceComparison();});
    LOG_FIRST(1,"native stack-source comparison owner: %llu",static_cast<unsigned long long>(comparison->Owner()));
    if(changed){const auto stats=comparison->Totals(token);
        LOGR("native stack-source comparison policy: %s;owner %llu reference_calls %llu native_calls %llu reference_words %llu native_words %llu handoffs %llu",*changed?"required":"reference",
            static_cast<unsigned long long>(comparison->Owner()),static_cast<unsigned long long>(stats.calls[0]),static_cast<unsigned long long>(stats.calls[1]),
            static_cast<unsigned long long>(stats.words[0]),static_cast<unsigned long long>(stats.words[1]),static_cast<unsigned long long>(stats.handoffs));
    }
}
} // namespace d3d

// Native scope implementation lives beside the existing serialized D3D state.
namespace d3d {
std::atomic<bool> g_native_preparations_enabled{[] {const char*v=std::getenv("TEMP_RECOMP_NATIVE_PREPARATIONS");return v&&std::strcmp(v,"1")==0;}()};
static temp_recomp::NativePreparationControl* PreparationComparison(){
    // No owner allocation, file access or producer-side dispatch on normal Play.
    static const auto owner=[]()->std::unique_ptr<temp_recomp::NativePreparationControl>{
        const char*path=std::getenv("TEMP_RECOMP_NATIVE_PREPARATION_CONTROL");
        if(!path||!*path)return {};
        return std::make_unique<temp_recomp::NativePreparationControl>(NativePreparationsEnabled(),std::filesystem::path(path));
    }();return owner.get();
}
thread_local NativePreparationScope*NativePreparationScope::current_=nullptr;
struct PreparationFpGuard {uint32_t csr=_mm_getcsr();~PreparationFpGuard(){_mm_setcsr(csr);}};
static void ValidateNativePreparationSelection(bool native){
    if(!native)return;PreparationFpGuard preserve;
    if(!IMAGE_NATIVE_PREPARATION_COUNT)throw std::runtime_error("Native preparation metadata unavailable;regenerate with native_preparation_scopes enabled");
    if(temp_recomp::UniformRecordsEnabled()||temp_recomp::StackUniformsEnabled())throw std::runtime_error("Choose one native uniform experiment");
}
void CheckNativePreparationConfiguration(){ValidateNativePreparationSelection(NativePreparationsEnabled());}
void InitializeNativePreparationComparison(){
    PreparationFpGuard preserve;
    if(auto*control=PreparationComparison()){
        ValidateNativePreparationSelection(control->Native());
        g_native_preparations_enabled.store(control->Native(),std::memory_order_relaxed);
    }
}
void PollNativePreparationComparison(){
    // Existing Swap holds the graphics lock and has drained old packets first.
    // A selection change may not split any open native or immediate primitive.
    if(auto*control=PreparationComparison()){
        PreparationFpGuard preserve;
        const bool idle=!NativePreparationScope::Current()&&!NativePrimitiveScope::Current()&&
            !NativeGatherPrimitiveScope::Current()&&!g_im_prim&&!g_im_capture.Planned();
        if(const auto changed=control->Poll(idle,ValidateNativePreparationSelection)){
            g_native_preparations_enabled.store(*changed,std::memory_order_relaxed);
            LOGR("native preparation comparison policy: %s",*changed?"required":"reference");
        }
    }
}
bool NativePreparationHost::Ready()const{return base==mem::Base()&&backing.Held()&&g_backend&&!gpu::g_extension&&!g_push_begin&&!g_im_prim;}
uint32_t NativePreparationHost::FpControl()const{return _mm_getcsr();}
uint32_t NativePreparationHost::VectorCount()const{return kVscCount;}
temp_recomp::NativeBatchSpan NativePreparationHost::Device()const{return {kDevice,XDK_CDevice_Size};}
bool NativePreparationHost::Mapped(uint32_t a,uint32_t n)const{return backing.Contains(a,n);}
temp_recomp::NativeConstantBatchArena NativePreparationHost::Arena()const{return {Dev(kDevPush),g_walk,Dev(kDevThreshold),g_scratch_push,g_scratch_size,kDevice,XDK_CDevice_Size};}
uint32_t NativePreparationHost::Canonical(uint32_t a)const{return mem::PhysicalFromVirtualInline(a);}
uint32_t NativePreparationHost::Read(uint32_t a)const{return R32(a);}
void NativePreparationHost::Write(uint32_t a,uint32_t v)const{W32(a,v);}
void NativePreparationHost::SuspendBacking()const{backing.Unlock();}
void NativePreparationHost::ResumeBacking()const{backing.Lock();}
void NativePreparationHost::Drain(uint32_t end)const{PreparationFpGuard preserve;Walk(end);}
void NativePreparationHost::Rewind(uint32_t cursor,uint32_t threshold)const{temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::PreparationRewind,cursor);SetDev(kDevPush,cursor);SetDev(kDevThreshold,threshold);g_walk=cursor;}
void NativePreparationHost::Publish(uint32_t end)const{temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::PreparationPublish,end);SetDev(kDevPush,end);g_walk=end;}
void NativePreparationHost::Constants(uint32_t first,uint32_t words,uint32_t source)const{
    const auto*destination=&g_state.vsc[first];const size_t bytes=size_t(words)*4;
    std::memcpy(const_cast<std::array<float,4>*>(destination),HostPtr(source),bytes);g_state.Mark(destination,bytes);
    const uint32_t count=words/4;
    const bool fold=first<=kVscFoldOffset&&kVscFoldOffset-first<count;
    const bool screen=first<=kVscScreen&&kVscScreen-first<count;
    // Bit copies and dirty marking do not touch FP status. Preserve it only
    // around inherited centering arithmetic;Drain has its own FP boundary.
    if(fold||screen){
        PreparationFpGuard preserve;
        if(fold)CentreVsConstant(kVscFoldOffset);
        if(screen)CentreVsConstant(kVscScreen);
    }
}
void NativePreparationScope::Begin(const X86Context&ctx,uint8_t*base,const temp_recomp::NativePreparationRegion&r){
    PreparationFpGuard preserve;
    std::unique_lock<temp_recomp::GuestRecursiveMutex> owner(Lock());
    if(!NativePreparationsEnabled())return; // Recheck selection after graphics ownership.
    if(current_||NativePrimitiveScope::Current()||NativeGatherPrimitiveScope::Current()||!r.valid_helpers||!r.valid_helpers())throw std::runtime_error("Native preparation nested scope or overridden helper;original graphics writer disabled");
    CheckNativePreparationConfiguration();state_.emplace(ctx,base,r,std::move(owner));
    LOG_FIRST(16,"native preparation scope active: %08X..%08X,%u uploads",r.begin,r.end,unsigned(r.uploads.size()));
    current_=this;
}
void NativePreparationScope::Store(X86Context&ctx,uint8_t*base){
    if(current_!=this||!state_||state_->host.base!=base)throw std::runtime_error("Native preparation scope identity rejected");
    auto&state=*state_;const auto index=state.transaction.Count();if(state.transaction.NeedsPendingDrain()){
        // The first pending drain also releases/reacquires the backing lease.
        PreparationFpGuard preserve;state.transaction.Store(ctx,state.host);
    }else state.transaction.Store(ctx,state.host);
    if(diag::Perf()){
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantCalls);
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantVectors,state.region.uploads[index].words/4);
    }
}
void NativePreparationScope::End(){
    PreparationFpGuard preserve;
    if(current_!=this)throw std::runtime_error("Native preparation scope exit identity rejected");
    try{if(std::uncaught_exceptions()==state_->exceptions)state_->transaction.Complete();}
    catch(...){current_=nullptr;state_.reset();throw;}
    current_=nullptr;state_.reset();
}
} // namespace d3d

// Whole counted primitives share one admitted mapping/graphics ownership scope.
namespace d3d {
const bool g_native_primitives_enabled=[] {const char*v=std::getenv("TEMP_RECOMP_NATIVE_PRIMITIVES");return v&&std::strcmp(v,"1")==0;}();
thread_local NativePrimitiveScope*NativePrimitiveScope::current_=nullptr;
namespace {
bool InitialCompactCapture(){static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_NATIVE_PRIMITIVE_COMPACT");return v&&std::strcmp(v,"1")==0;}();return enabled;}
struct PrimitiveCaptureComparison {
    temp_recomp::InlineConstantControl selection;
    uint64_t scopes=0,vertices=0,compact_scopes=0;
    bool selected;
    explicit PrimitiveCaptureComparison(std::filesystem::path path):selection(InitialCompactCapture()?temp_recomp::InlineConstantPolicy::NativeRequired:temp_recomp::InlineConstantPolicy::Reference,std::move(path)),selected(selection.Current()==temp_recomp::InlineConstantPolicy::NativeRequired){}
};
PrimitiveCaptureComparison* CaptureComparison(){
    static std::unique_ptr<PrimitiveCaptureComparison>control=[] {
        const char*path=std::getenv("TEMP_RECOMP_NATIVE_PRIMITIVE_COMPACT_CONTROL");
        if(!path||!*path)return std::unique_ptr<PrimitiveCaptureComparison>{};
        if(!NativePrimitivesEnabled())throw std::runtime_error("Primitive capture comparison requires native primitive scopes");
        return std::make_unique<PrimitiveCaptureComparison>(std::filesystem::path(path));
    }();return control.get();
}
bool CompactCaptureSelected(){if(auto*c=CaptureComparison())return c->selection.Current()==temp_recomp::InlineConstantPolicy::NativeRequired;return InitialCompactCapture();}
void ObservePrimitiveCapture(uint32_t vertices,bool compact){
    if(auto*c=CaptureComparison();c&&vertices){++c->scopes;c->vertices+=vertices;c->compact_scopes+=unsigned(compact);}
}
}
void PollNativePrimitiveCaptureComparison(){
    // Called under the existing graphics lock,after pending source work drains.
    // Never change a row format while a primitive or its capture plan is open.
    if(g_im_prim||g_im_capture.Planned())return;
    if(auto*c=CaptureComparison())if(const auto changed=c->selection.Poll()){
        LOGR("native primitive capture comparison interval: mode=%s scopes=%llu vertices=%llu compact=%llu",c->selected?"required":"reference",(unsigned long long)c->scopes,(unsigned long long)c->vertices,(unsigned long long)c->compact_scopes);
        c->scopes=c->vertices=c->compact_scopes=0;c->selected=*changed==temp_recomp::InlineConstantPolicy::NativeRequired;
        LOGR("native primitive capture comparison policy: %s",temp_recomp::InlineConstantPolicyName(*changed));
    }
}

void CheckNativePrimitiveConfiguration(){
    if(!NativePrimitivesEnabled())return;PreparationFpGuard preserve;
    if(!IMAGE_NATIVE_PRIMITIVE_COUNT&&!IMAGE_NATIVE_GATHER_PRIMITIVE_COUNT)throw std::runtime_error("Native primitive metadata unavailable;regenerate with native_primitive_scopes enabled");
    (void)temp_recomp::RuntimeVertexAttributePolicy(); // Validate selection;library-wide calls may surround proved loops.
}
bool NativePrimitiveHost::Ready(uint32_t p)const{return base==mem::Base()&&backing.Held()&&g_backend&&!gpu::g_extension&&!g_push_begin&&g_im_prim==p;}
uint32_t NativePrimitiveHost::VertexCount()const{return ImmediateRowsCount(g_im_capture);}
uint32_t NativePrimitiveHost::FpControl()const{return _mm_getcsr();}
temp_recomp::NativeBatchSpan NativePrimitiveHost::Device()const{return {kDevice,XDK_CDevice_Size};}
temp_recomp::NativeBatchSpan NativePrimitiveHost::DeviceCell()const{return {kDevicePtr,4};}
bool NativePrimitiveHost::Mapped(uint32_t a,uint32_t n)const{return backing.Contains(a,n);}
temp_recomp::NativeConstantBatchArena NativePrimitiveHost::Arena()const{return {Dev(kDevPush),g_walk,Dev(kDevThreshold),g_scratch_push,g_scratch_size,kDevice,XDK_CDevice_Size};}
uint32_t NativePrimitiveHost::Canonical(uint32_t a)const{return mem::PhysicalFromVirtualInline(a);}
uint32_t NativePrimitiveHost::Read(uint32_t a)const{return R32(a);}
void NativePrimitiveHost::Write(uint32_t a,uint32_t v)const{W32(a,v);}
bool NativePrimitiveHost::QueuedPrefixComplete(uint32_t p,uint32_t end)const{
    return backing.Held()&&temp_recomp::CompleteQueuedGraphicsPrefix(p,end,kVscCount,kVscPush,kVscMethod,[](uint32_t a){return R32(a);});
}
void NativePrimitiveHost::SuspendBacking()const{backing.Unlock();}
void NativePrimitiveHost::ResumeBacking()const{backing.Lock();}
uint32_t NativePrimitiveHost::Drain(uint32_t end)const{PreparationFpGuard preserve;Walk(end);return _mm_getcsr()&0x3f;}
void NativePrimitiveHost::Rewind(uint32_t c,uint32_t t)const{temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::PrimitiveRewind,c);
    SetDev(kDevPush,c);SetDev(kDevThreshold,t);g_walk=c;
    if(diag::Perf())temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeAttributeRewinds);
}
void NativePrimitiveHost::Publish(uint32_t end)const{temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::PrimitivePublish,end);SetDev(kDevPush,end);g_walk=end;}
void NativePrimitiveHost::MergeFpStatus(uint32_t f)const{_mm_setcsr(_mm_getcsr()|(f&0x3f));}
template<int Known>static uint32_t PrimitiveAttributes(temp_recomp::VertexAttributeWriterKind dynamic_kind,uint32_t slot,const std::array<uint32_t,4>&a,uint32_t incoming_fp){
    const auto kind=Known<0?dynamic_kind:temp_recomp::VertexAttributeWriterKind(Known);
    // Integer/bit copies do not touch FP status. The transaction supplies the
    // current checked snapshot, including status published by an arena refill.
    using K=temp_recomp::VertexAttributeWriterKind;bool valid=false;uint32_t flags=0;
    if(g_im_capture.Planned()&&!g_im_capture.Active())g_im_capture.Prepare(uint16_t(g_im_mask),g_im_vertices);
    if(slot<16)g_indexed_carryover.Invalidate(uint16_t(1u<<slot));
    if(kind==K::Float2)valid=temp_recomp::WriteVertexFloat2(g_im_attr,slot,a[0],a[1]);
    else if(kind==K::Float4)valid=temp_recomp::WriteVertexFloat4(g_im_attr,slot,a[0],a[1],a[2],a[3]);
    else{const uint32_t packed=kind==K::Bytes4?(a[0]&255)|((a[1]&255)<<8)|((a[2]&255)<<16)|((a[3]&255)<<24):(a[0]&0xff00ff00)|((a[0]&255)<<16)|((a[0]>>16)&255);
        const auto result=temp_recomp::WriteVertexUnorm8Deferred(g_im_attr,slot,packed,incoming_fp);valid=result.accepted;flags=result.fp_status;}
    if(!valid)throw std::runtime_error("Native primitive FP-snapshot attribute rejected");
    g_im_mask|=1u<<slot;
    if(!slot){
        struct Restore {uint32_t fp;~Restore(){_mm_setcsr(fp);}}restore{incoming_fp};
        if(g_im_capture.Active())g_im_capture.Append(std::span<const float,64>(g_im_attr),uint16_t(g_im_mask),g_im_vertices);
        else AppendImmediateVertex();flags|=_mm_getcsr()&0x3f;
    }
    return flags;
}
uint32_t NativePrimitiveHost::Attributes(temp_recomp::VertexAttributeWriterKind kind,uint32_t slot,const std::array<uint32_t,4>&a,uint32_t incoming_fp)const{return PrimitiveAttributes<-1>(kind,slot,a,incoming_fp);}
template<temp_recomp::VertexAttributeWriterKind Known>uint32_t NativePrimitiveHost::AttributesKnown(uint32_t slot,const std::array<uint32_t,4>&a,uint32_t incoming_fp)const{static_assert(unsigned(Known)<4);return PrimitiveAttributes<int(Known)>(Known,slot,a,incoming_fp);}
template<temp_recomp::VertexAttributeWriterKind Known>void NativePrimitiveScope::StoreKnown(X86Context&ctx,uint8_t*base){
    static_assert(unsigned(Known)<4);
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native primitive scope identity rejected");
    state_->transaction.template StoreKnown<Known>(ctx,state_->host);
    constexpr uint32_t words[]={2,4,1,1};++state_->calls;state_->words+=words[unsigned(Known)];
}
template<temp_recomp::VertexAttributeWriterKind Known,const temp_recomp::NativePrimitiveCallProof&Proof>void NativePrimitiveScope::StoreStatic(X86Context&ctx,uint8_t*base){
        static_assert(unsigned(Known)<4);
        if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native primitive scope identity rejected");
        state_->transaction.template StoreStatic<Known,Proof>(ctx,state_->host);
        constexpr uint32_t words[]={2,4,1,1};++state_->calls;state_->words+=words[unsigned(Known)];
    }

// The image compiler lists only structurally proved immutable call sites.
// Keep host access and specialization together in this runtime translation unit.
#ifdef IMAGE_NATIVE_PRIMITIVE_STATIC_STORES
#define TEMP_INSTANTIATE_PRIMITIVE_STORE(kind,proof) template void NativePrimitiveScope::StoreStatic<kind,proof>(X86Context&,uint8_t*);
IMAGE_NATIVE_PRIMITIVE_STATIC_STORES(TEMP_INSTANTIATE_PRIMITIVE_STORE)
#undef TEMP_INSTANTIATE_PRIMITIVE_STORE
#endif
void NativePrimitiveScope::StoreFloat2(X86Context&ctx,uint8_t*base){StoreKnown<temp_recomp::VertexAttributeWriterKind(0)>(ctx,base);}
void NativePrimitiveScope::StoreFloat4(X86Context&ctx,uint8_t*base){StoreKnown<temp_recomp::VertexAttributeWriterKind(1)>(ctx,base);}
void NativePrimitiveScope::StoreBytes4(X86Context&ctx,uint8_t*base){StoreKnown<temp_recomp::VertexAttributeWriterKind(2)>(ctx,base);}
void NativePrimitiveScope::StoreColor(X86Context&ctx,uint8_t*base){StoreKnown<temp_recomp::VertexAttributeWriterKind(3)>(ctx,base);}
void NativePrimitiveScope::StoreFloat2(X86Context&ctx,uint8_t*base,const temp_recomp::NativePrimitiveCallProof&proof){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native primitive scope identity rejected");
    state_->transaction.StorePreparedKnown<temp_recomp::VertexAttributeWriterKind(0)>(ctx,state_->host,proof);
    ++state_->calls;state_->words+=2;
}
void NativePrimitiveScope::StoreFloat4(X86Context&ctx,uint8_t*base,const temp_recomp::NativePrimitiveCallProof&proof){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native primitive scope identity rejected");
    state_->transaction.StorePreparedKnown<temp_recomp::VertexAttributeWriterKind(1)>(ctx,state_->host,proof);
    ++state_->calls;state_->words+=4;
}
void NativePrimitiveScope::StoreBytes4(X86Context&ctx,uint8_t*base,const temp_recomp::NativePrimitiveCallProof&proof){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native primitive scope identity rejected");
    state_->transaction.StorePreparedKnown<temp_recomp::VertexAttributeWriterKind(2)>(ctx,state_->host,proof);
    ++state_->calls;state_->words+=1;
}
void NativePrimitiveScope::StoreColor(X86Context&ctx,uint8_t*base,const temp_recomp::NativePrimitiveCallProof&proof){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native primitive scope identity rejected");
    state_->transaction.StorePreparedKnown<temp_recomp::VertexAttributeWriterKind(3)>(ctx,state_->host,proof);
    ++state_->calls;state_->words+=1;
}
void NativePrimitiveScope::Begin(X86Context&ctx,uint8_t*base,const temp_recomp::NativePrimitiveRegion&r){
    PreparationFpGuard preserve;
    if(current_||NativeGatherPrimitiveScope::Current()||NativePreparationScope::Current())throw std::runtime_error("Nested native primitive ownership");
    CheckNativePrimitiveConfiguration();
    // Initialize optional diagnostic file control before taking mapped backing.
    (void)CompactCaptureSelected();state_.emplace(ctx,base,r);
    const bool compact=CompactCaptureSelected(); // now serialized with frame-boundary policy changes
    if(compact){uint16_t mask=0;for(auto schedule:r.schedules)for(auto call:schedule.calls)mask|=uint16_t(1u<<call.slot);g_im_capture.Plan(mask);}
    LOG_FIRST(8,"native primitive scope active: %08X..%08X,%u vertices",r.begin,r.end,state_->transaction.PlannedVertices());
    if(r.fixed_vertices)LOG_FIRST(1,"native fixed primitive scope active: %08X..%08X,%u vertices",r.begin,r.end,r.fixed_vertices);
    if(r.indexed_count)LOG_FIRST(1,"native indexed primitive scope active: %08X..%08X,%u vertices",r.begin,r.end,state_->transaction.PlannedVertices());
    if(r.witnessed_sources)LOG_FIRST(1,"native witnessed primitive scope active: %08X..%08X,%u vertices",r.begin,r.end,state_->transaction.PlannedVertices());
    if(r.stack_count&&!r.indexed_count)LOG_FIRST(1,"native grouped primitive scope active: %08X..%08X,%u vertices",r.begin,r.end,state_->transaction.PlannedVertices());
    current_=this;
}
void NativePrimitiveScope::Store(X86Context&ctx,uint8_t*base,temp_recomp::VertexAttributeWriterKind kind){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native primitive scope identity rejected");
    state_->transaction.Store(ctx,state_->host,kind);
    constexpr uint32_t words[]={2,4,1,1};++state_->calls;state_->words+=words[unsigned(kind)];
}
thread_local NativeGatherPrimitiveScope*NativeGatherPrimitiveScope::current_=nullptr;
void NativeGatherPrimitiveScope::Begin(X86Context&ctx,uint8_t*base,const temp_recomp::NativeGatherPrimitiveRegion&r,const temp_recomp::NativeGatherBodyProof*proof){
    PreparationFpGuard preserve;
    if(current_||NativePrimitiveScope::Current()||NativePreparationScope::Current())throw std::runtime_error("Nested native gather ownership");
    CheckNativePrimitiveConfiguration();
    (void)CompactCaptureSelected();state_.emplace(ctx,base,r,proof);
    if(CompactCaptureSelected()){uint16_t mask=0;for(auto call:r.paths[state_->transaction.SelectedPath()].calls)mask|=uint16_t(1u<<call.slot);g_im_capture.Plan(mask);}
    LOG_FIRST(1,"native gather primitive scope active: %08X..%08X,%u vertices",r.reads.begin,r.reads.end,state_->transaction.PlannedVertices());
    current_=this;
}
void NativeGatherPrimitiveScope::Index(X86Context&ctx,uint8_t*base,uint32_t pc){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native gather checkpoint identity rejected");
    state_->transaction.Index(ctx,pc,state_->host);
}
void NativeGatherPrimitiveScope::Index(X86Context&ctx,uint8_t*base,const temp_recomp::NativeGatherCheckpoint&checkpoint){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native gather checkpoint identity rejected");
    state_->transaction.Index(ctx,checkpoint,state_->host);
}

template<const temp_recomp::NativeGatherCheckpoint&Checkpoint>void NativeGatherPrimitiveScope::IndexStatic(X86Context&ctx,uint8_t*base){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native gather checkpoint identity rejected");
    state_->transaction.template IndexStatic<Checkpoint>(ctx,state_->host);
}
#ifdef IMAGE_NATIVE_GATHER_STATIC_CHECKPOINTS
#define TEMP_INSTANTIATE_GATHER_CHECKPOINT(checkpoint) template void NativeGatherPrimitiveScope::IndexStatic<checkpoint>(X86Context&,uint8_t*);
IMAGE_NATIVE_GATHER_STATIC_CHECKPOINTS(TEMP_INSTANTIATE_GATHER_CHECKPOINT)
#undef TEMP_INSTANTIATE_GATHER_CHECKPOINT
#endif


template<const auto&Proof>void NativeGatherPrimitiveScope::StoreStatic(X86Context&ctx,uint8_t*base){
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native gather scope identity rejected");
    state_->transaction.template StoreStatic<Proof>(ctx,state_->host);
    constexpr uint32_t words[]={2,4,1,1};++state_->calls;state_->words+=words[unsigned(Proof.Kind())];
}
#ifdef IMAGE_NATIVE_GATHER_STATIC_STORES
#define TEMP_INSTANTIATE_GATHER_STORE(proof) template void NativeGatherPrimitiveScope::StoreStatic<proof>(X86Context&,uint8_t*);
IMAGE_NATIVE_GATHER_STATIC_STORES(TEMP_INSTANTIATE_GATHER_STORE)
#undef TEMP_INSTANTIATE_GATHER_STORE
#endif

template<temp_recomp::VertexAttributeWriterKind Known>void NativeGatherPrimitiveScope::StoreKnown(X86Context&ctx,uint8_t*base){
    static_assert(unsigned(Known)<4);
    if(current_!=this||!state_||state_->host.base!=base||&state_->ctx!=&ctx)throw std::runtime_error("Native gather writer identity rejected");
    state_->transaction.template StoreKnown<Known>(ctx,state_->host);
    constexpr uint32_t words[]={2,4,1,1};++state_->calls;state_->words+=words[unsigned(Known)];
}
void NativeGatherPrimitiveScope::StoreFloat2(X86Context&c,uint8_t*b){StoreKnown<temp_recomp::VertexAttributeWriterKind(0)>(c,b);}
void NativeGatherPrimitiveScope::StoreFloat4(X86Context&c,uint8_t*b){StoreKnown<temp_recomp::VertexAttributeWriterKind(1)>(c,b);}
void NativeGatherPrimitiveScope::StoreBytes4(X86Context&c,uint8_t*b){StoreKnown<temp_recomp::VertexAttributeWriterKind(2)>(c,b);}
void NativeGatherPrimitiveScope::StoreColor(X86Context&c,uint8_t*b){StoreKnown<temp_recomp::VertexAttributeWriterKind(3)>(c,b);}
void NativeGatherPrimitiveScope::End(){
    if(current_!=this)throw std::runtime_error("Native gather exit identity rejected");
    try{if(std::uncaught_exceptions()==state_->exceptions){
        state_->transaction.Complete(state_->ctx,state_->host);
        ObservePrimitiveCapture(state_->transaction.CompletedVertices(),g_im_capture.Active());
        if(diag::Perf()){
            using M=temp_recomp::SourceGraphicsMetric;
            temp_recomp::RecordSourceGraphics(M::NativeAttributeCalls,state_->calls);
            temp_recomp::RecordSourceGraphics(M::NativeAttributeWords,state_->words);
            temp_recomp::RecordSourceGraphics(M::NativeAttributeActiveCalls,state_->calls);
            temp_recomp::RecordSourceGraphics(M::NativeAttributeEmittedVertices,state_->transaction.CompletedVertices());
        }
    }}catch(...){current_=nullptr;state_.reset();throw;}
    current_=nullptr;state_.reset();
}

void NativePrimitiveScope::End(){
    if(current_!=this)throw std::runtime_error("Native primitive exit identity rejected");
    try{if(std::uncaught_exceptions()==state_->exceptions){
        state_->transaction.Complete(state_->ctx,state_->host);
        ObservePrimitiveCapture(state_->transaction.CompletedVertices(),g_im_capture.Active());
        if(diag::Perf()){
            using M=temp_recomp::SourceGraphicsMetric;
            temp_recomp::RecordSourceGraphics(M::NativeAttributeCalls,state_->calls);
            temp_recomp::RecordSourceGraphics(M::NativeAttributeWords,state_->words);
            temp_recomp::RecordSourceGraphics(M::NativeAttributeActiveCalls,state_->calls);
            temp_recomp::RecordSourceGraphics(M::NativeAttributeEmittedVertices,state_->transaction.CompletedVertices());
        }
    }}
    catch(...){current_=nullptr;state_.reset();throw;}
    current_=nullptr;state_.reset();
}
} // namespace d3d

#if HAS_TEMP_InlineVertexConstantWriter
struct StackUniformHost {
    uint8_t* base;
    bool Ready()const{return g_backend&&!gpu::g_extension&&!g_push_begin;}
    uint32_t Read(uint32_t p)const{return R32(p);}
    void Write(uint32_t p,uint32_t v)const{W32(p,v);}
    uint32_t Cursor()const{return Dev(kDevPush);}
    uint32_t Threshold()const{return Dev(kDevThreshold);}
    void Reserve(X86Context&ctx)const{GUEST(D3DDevice_MakeSpace)(ctx,base);}
    bool Reserved(uint32_t at,uint32_t bytes)const{return at==Dev(kDevPush)&&at>=g_scratch_push&&
        uint64_t(at)+bytes<=uint64_t(g_scratch_push)+g_scratch_size;}
    uint32_t VectorCount()const{return kVscCount;}
    uint32_t Canonical(uint32_t p)const{return mem::PhysicalFromVirtualInline(p);}
    void Copy(uint32_t out,uint32_t in,uint32_t bytes)const{std::memcpy(HostPtr(out),HostPtr(in),bytes);}
    void Publish(uint32_t end)const{SetDev(kDevPush,end);}
};
#endif
#if HAS_TEMP_InlineVertexConstantWriter && IMAGE_NATIVE_STACK_UNIFORM_WRITER
template<size_t Index>static void ProduceNativeStackUniform(X86Context&ctx,uint8_t*base){
    constexpr auto site=image_native_stack_uniform_sites[Index];StackUniformHost host{base};
    temp_recomp::ProduceStackUniform<site.first,site.words,site.source_delta>(ctx,host,
        IMAGE_NATIVE_STACK_UNIFORM_WRITER+temp_recomp::InlineConstantWriter::make_space_return_offset);
    static logx::OnceNotice announced;
    if(announced.Claim())LOGI("native stack uniform site active: call %08X,first %u,words %u",site.call,site.first,site.words);
    if(diag::Perf()){
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantCalls);
        temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantVectors,site.words/4);
    }
}
struct StackUniformDispatch {uint32_t return_pc;void(*produce)(X86Context&,uint8_t*);};
template<size_t...Index>static constexpr auto StackUniformDispatchTable(std::index_sequence<Index...>){
    return std::array<StackUniformDispatch,sizeof...(Index)>{{{image_native_stack_uniform_sites[Index].return_pc,&ProduceNativeStackUniform<Index>}...}};
}
static bool DispatchNativeStackUniform(X86Context&ctx,uint8_t*base){
    if(!temp_recomp::StackUniformsEnabled())return false;
    if(!temp_recomp::InlineSpan(ctx.esp,12))throw std::runtime_error("Invalid native stack uniform entry stack");
    static constexpr auto sites=StackUniformDispatchTable(std::make_index_sequence<image_native_stack_uniform_sites.size()>{});
    const uint32_t pc=R32(ctx.esp);
    auto found=std::lower_bound(sites.begin(),sites.end(),pc,[](const auto&s,uint32_t p){return s.return_pc<p;});
    // Unconverted call sites retain their existing explicitly selected policy.
    // A matched native contract failure throws;it never invokes the source writer.
    if(found==sites.end()||found->return_pc!=pc)return false;
    found->produce(ctx,base);return true;
}
#endif
#if HAS_TEMP_InlineVertexConstantWriter
#if HAS_TEMP_ConstantLargeReserve
X86_EXTERN_FUNC(GUEST(TEMP_ConstantLargeReserve));
#endif
struct NativeUniformHost:StackUniformHost {
    explicit NativeUniformHost(uint8_t*p):StackUniformHost{p}{}
    void ReserveLarge(X86Context&ctx)const{
#if HAS_TEMP_ConstantLargeReserve
        GUEST(TEMP_ConstantLargeReserve)(ctx,base);
#else
        throw std::runtime_error("Native uniform large reservation is not bound");
#endif
    }
    void CopyForward(X86Context&ctx)const{x86_rep_movs(ctx,base,4);}
};
#endif
#if HAS_TEMP_InlineVertexConstantWriter
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_InlineVertexConstantWriter));
X86_FUNC(GUEST(TEMP_InlineVertexConstantWriter)) {
    temp_recomp::UniformCallCaptureScope<X86Context> capture(ctx,base);
#if IMAGE_NATIVE_PREPARATION_COUNT
    if(auto*scope=d3d::NativePreparationScope::Current()){scope->Store(ctx,base);return;}
#endif
    if(auto* observer=temp_recomp::UniformCallerObservation(diag::Perf())) {
        // Observation must not turn a malformed native request into a fault.
        // Every page touched by the extra argument reads is checked first.
        const uint32_t sp=ctx.esp;
        if(temp_recomp::InlineSpan(sp,12)&&mem::IsCommitted(sp)&&mem::IsCommitted(sp+11))
            observer->Record(R32(sp),R32(sp+4)+96u,ctx.eax);
        else observer->Unclassified();
    }
#if !IMAGE_NATIVE_STACK_UNIFORM_WRITER
    if(temp_recomp::StackUniformsEnabled())throw std::runtime_error("Native stack uniform metadata is unavailable; rebuild the recompiler and regenerate this image");
#endif
    if(temp_recomp::UniformRecordsEnabled()){
        if(temp_recomp::StackUniformsEnabled())throw std::runtime_error("Choose one native uniform experiment");
        NativeUniformHost host(base);
        temp_recomp::ProduceUniformRecord(ctx,host,SYM(TEMP_InlineVertexConstantWriter)+temp_recomp::InlineConstantWriter::make_space_return_offset,
            SYM(TEMP_InlineVertexConstantWriter)+temp_recomp::InlineConstantWriter::large_reserve_return_offset);
        static logx::OnceNotice announced;
        if(announced.Claim())LOGI("native uniform record producer active;Xbox constant packet encoding disabled");
        if(diag::Perf()){
            temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeConstantCalls);
        }
        return;
    }
#if IMAGE_NATIVE_STACK_UNIFORM_WRITER
    if(DispatchNativeStackUniform(ctx,base))return;
#endif
    const auto policy=temp_recomp::RuntimeInlineConstantControl().Current();
    if(!temp_recomp::TryInlineConstantPolicy(policy,ctx.eax)) {GUEST_ORIG(TEMP_InlineVertexConstantWriter)(ctx,base);return;}
    constexpr uint32_t large_return_pc=
#if HAS_TEMP_ConstantLargeReserve
        SYM(TEMP_InlineVertexConstantWriter)+temp_recomp::InlineConstantWriter::large_reserve_return_offset;
#else
        0;
#endif
    if(policy==temp_recomp::InlineConstantPolicy::Native24Required) {
        if(base==mem::Base() && TryNativeInlineConstantWriter<0,24,0,true>(ctx,
            SYM(TEMP_InlineVertexConstantWriter)+temp_recomp::InlineConstantWriter::make_space_return_offset,large_return_pc))return;
        throw std::runtime_error("Native24 inline constant contract rejected; original writer disabled for selected update");
    }
    if(TryNativeInlineConstantWriter(ctx,SYM(TEMP_InlineVertexConstantWriter)+
        temp_recomp::InlineConstantWriter::make_space_return_offset,large_return_pc))return;
    if(policy==temp_recomp::InlineConstantPolicy::NativeRequired)
        throw std::runtime_error("Native-only inline vertex constant update is unsupported; packet writer disabled");
    if(diag::Perf())temp_recomp::RecordInlineConstantFallback(ctx.eax);
    GUEST_ORIG(TEMP_InlineVertexConstantWriter)(ctx,base);
}
#endif

// Original packet reservations remain opaque. Serialize existing effects first,
// then write native attributes directly, preserving guest-visible bookkeeping.
template<temp_recomp::VertexAttributeWriterKind kind>
bool TryNativeVertexAttributeWriterKind(X86Context& ctx,uint32_t refill_return_pc) {
    if(!g_backend||gpu::g_extension||g_push_begin)return false;
    temp_recomp::ProducerCallLock lock(g_lock);
    temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::AttributeNative,unsigned(kind));
    const unsigned index=unsigned(kind);if(index>=4)return false;
    constexpr uint32_t arguments[]={3,5,5,2};
    const uint32_t stack=ctx.esp;
    if(stack<0x10000||uint64_t(stack)+4+arguments[index]*4>UINT32_MAX||R32(kDevicePtr)!=kDevice)return false;
    temp_recomp::VertexAttributeRequest request{kind,R32(stack+4),stack,Dev(kDevPush),Dev(kDevThreshold),
        g_walk,g_scratch_push,g_scratch_size,kDevice,XDK_CDevice_Size,kDevicePtr,refill_return_pc};
    auto plan=temp_recomp::PlanVertexAttributeUpdate(request,[](uint32_t address){return mem::PhysicalFromVirtualInline(address);});
    // A full arena may still contain older work. The original MakeSpace drains
    // it before rewinding. Prove the same no-allocation arena/alias contract
    // first; then drain under the existing producer lock and recheck ownership.
    if(!plan && request.cursor>=request.threshold && request.read_cursor>=request.scratch &&
       request.read_cursor<request.cursor && !(request.read_cursor&3)) {
        auto consumed=request;consumed.read_cursor=consumed.cursor;
        if(temp_recomp::PlanVertexAttributeUpdate(consumed,[](uint32_t address){return mem::PhysicalFromVirtualInline(address);})) {
            Walk(request.cursor);
            if(g_walk==request.cursor && Dev(kDevPush)==request.cursor && Dev(kDevThreshold)==request.threshold &&
               g_scratch_push==request.scratch && g_scratch_size==request.scratch_bytes && R32(kDevicePtr)==kDevice &&
               ctx.esp==stack && R32(stack+4)==request.slot) {
                consumed.read_cursor=g_walk;
                plan=temp_recomp::PlanVertexAttributeUpdate(consumed,[](uint32_t address){return mem::PhysicalFromVirtualInline(address);});
                if(plan && diag::Perf()) {
                    static logx::OnceNotice announced;
                    if(announced.Claim())LOGI("native attribute pending refill: kind %u; unread %u bytes; no allocation",index,request.cursor-request.read_cursor);
                }
            }
        }
    }
    if(!plan)return false;
    if(!plan->rewind) {
        if(g_walk!=plan->cursor)Walk(plan->cursor);
        if(g_walk!=plan->cursor||Dev(kDevPush)!=plan->cursor)return false;
    }
    const uint32_t x=R32(stack+8),y=arguments[index]>2?R32(stack+12):0;
    const uint32_t z=arguments[index]>3?R32(stack+16):0,w=arguments[index]>4?R32(stack+20):0;
    // These are the original pushes, even though ESI/EDI stay in native locals.
    W32(stack-4,ctx.esi);
    if(plan->saved_bytes==8)W32(stack-8,ctx.edi);
    if(plan->rewind) {
        W32(stack-plan->saved_bytes-4,refill_return_pc);
        SetDev(kDevPush,plan->cursor);SetDev(kDevThreshold,g_scratch_push+g_scratch_size-0x1000);g_walk=plan->cursor;
    }
    using Kind=temp_recomp::VertexAttributeWriterKind;
    g_indexed_carryover.Invalidate(uint16_t(1u<<plan->slot));
    if(kind==Kind::Float2) {
        temp_recomp::WriteVertexFloat2(g_im_attr,plan->slot,x,y);ctx.ecx=x;ctx.edx=y;
    }else if(kind==Kind::Float4) {
        temp_recomp::WriteVertexFloat4(g_im_attr,plan->slot,x,y,z,w);ctx.ecx=z;ctx.edx=w;
    }else if(kind==Kind::Bytes4) {
        const uint32_t packed=(x&255)|((y&255)<<8)|((z&255)<<16)|((w&255)<<24);
        temp_recomp::WriteVertexUnorm8(g_im_attr,plan->slot,packed);ctx.ecx=packed;ctx.edx=x&255;
    }else {
        const uint32_t packed=(x&0xff00ff00)|((x&255)<<16)|((x>>16)&255);
        temp_recomp::WriteVertexUnorm8(g_im_attr,plan->slot,packed);ctx.ecx=x&0xff00ff00;ctx.edx=packed;
    }
    const bool active=g_im_prim!=0;
    if(active) {
        g_im_mask|=1u<<plan->slot;
        if(plan->slot==0)AppendImmediateVertex();
    }
    SetDev(kDevPush,plan->end);g_walk=plan->end;
    Return(ctx,plan->end,plan->stack_bytes/4);
    if(diag::Perf()) {
        using M=temp_recomp::SourceGraphicsMetric;
        temp_recomp::RecordSourceGraphics(M::NativeAttributeCalls);
        temp_recomp::RecordSourceGraphics(M::NativeAttributeWords,index==0?2:index==1?4:1);
        if(plan->rewind)temp_recomp::RecordSourceGraphics(M::NativeAttributeRewinds);
        if(active)temp_recomp::RecordSourceGraphics(M::NativeAttributeActiveCalls);
        if(active&&plan->slot==0)temp_recomp::RecordSourceGraphics(M::NativeAttributeEmittedVertices);
    }
    return true;
}
// Shape names are supplied only by automatic scanner/binder output. Original
// implementations are selected only by the explicit reference comparison.
// Native mode rejects unsupported states instead of generating source packets.
// Dynamic callers retain the same rejection contract. Recognized generated
// wrappers below select a kind at compile time and bypass this dispatcher.
bool TryNativeVertexAttributeWriter(X86Context& ctx,temp_recomp::VertexAttributeWriterKind kind,uint32_t pc) {
    using K=temp_recomp::VertexAttributeWriterKind;
    switch(unsigned(kind)) {
    case 0:return TryNativeVertexAttributeWriterKind<K(0)>(ctx,pc);
    case 1:return TryNativeVertexAttributeWriterKind<K(1)>(ctx,pc);
    case 2:return TryNativeVertexAttributeWriterKind<K(2)>(ctx,pc);
    case 3:return TryNativeVertexAttributeWriterKind<K(3)>(ctx,pc);
    default:
        if(!g_backend||gpu::g_extension||g_push_begin)return false;
        temp_recomp::ProducerCallLock lock(g_lock);
        return false;
    }
}
#define TEMP_NATIVE_ATTRIBUTE_WRITER(name, index) \
    X86_EXTERN_FUNC(GUEST_ORIG(name)); \
    X86_FUNC(GUEST(name)) { \
        const auto policy=temp_recomp::RuntimeVertexAttributePolicy(); \
        if(policy==temp_recomp::VertexAttributePolicy::Reference){temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);GUEST_ORIG(name)(ctx,base);return;} \
        if(TryNativeVertexAttributeWriterKind<temp_recomp::kVertexAttributeWriterShapes[index].kind>(ctx, \
            SYM(name)+temp_recomp::kVertexAttributeWriterShapes[index].refill_operand+4))return; \
        temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock); \
        throw std::runtime_error("Native-only vertex attribute update is unsupported; packet writer disabled"); \
    }
#if HAS_TEMP_InlineVertexAttribute2f
TEMP_NATIVE_ATTRIBUTE_WRITER(TEMP_InlineVertexAttribute2f,0)
#endif
#if HAS_TEMP_InlineVertexAttribute4f
TEMP_NATIVE_ATTRIBUTE_WRITER(TEMP_InlineVertexAttribute4f,1)
#endif
#if HAS_TEMP_InlineVertexAttribute4ub
TEMP_NATIVE_ATTRIBUTE_WRITER(TEMP_InlineVertexAttribute4ub,2)
#endif
#if HAS_TEMP_InlineVertexAttributeColor
TEMP_NATIVE_ATTRIBUTE_WRITER(TEMP_InlineVertexAttributeColor,3)
#endif
#undef TEMP_NATIVE_ATTRIBUTE_WRITER


// CPU vertex-buffer access only. Pixel containers retain their readback path.
// The queue tracks original resource identities even when it snapshots headers
// or converts a stream to a borrowed native pointer. WaitResource retires those
// uses before the CPU can touch bytes. Source timestamps are not host fence IDs.
struct NativeSurfaceLockServices {
    uint32_t Read(uint32_t a)const{return R32(a);}
    uint8_t Read8(uint32_t a)const{return *static_cast<const uint8_t*>(kernel::HostPtr(a));}
    void Write(uint32_t a,uint32_t v)const{W32(a,v);}
    uint32_t Canonical(uint32_t a)const{return mem::PhysicalFromVirtual(a);}
    bool Mapped(uint32_t a,uint32_t n)const {
        const uint64_t end=uint64_t(a)+n;if(!n||end>UINT32_MAX)return false;
        for(uint64_t page=a&~uint64_t(4095);page<end;page+=4096)
            if(!mem::IsCommitted(uint32_t(page)))return false;
        return true;
    }
    void Drain()const{Walk(Dev(kDevPush));}
    void Sync(uint32_t resource,uint32_t bytes)const{g_backend->Sync(mem::VirtualFromPhysical(R32(resource+4)),bytes);}
    void SyncLate(uint32_t resource,uint32_t bytes)const{g_backend->SyncLate(mem::VirtualFromPhysical(R32(resource+4)),bytes);}
    void MarkDirty(uint32_t resource)const{gpu::MarkDirty(resource);}
};
HLE_ABI_(hle_abi_Lock2DSurface,hle_args_Lock2DSurface,"Lock2DSurface",::hle::Map{},
    !hle_abi_Lock2DSurface::map.mapped || hle_abi_Lock2DSurface::map.n==6);
X86_EXTERN_FUNC(GUEST_ORIG(Lock2DSurface));
X86_FUNC(GUEST(Lock2DSurface)) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    if(temp_recomp::RuntimeSurfaceLockPolicy()==temp_recomp::SurfaceLockPolicy::Reference) {
        hle_args_Lock2DSurface a{ctx};const uint32_t res=a[0];
        if(res&&g_backend){
            std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);Walk(Dev(kDevPush));
            if(a[5]&0x20)g_backend->SyncLate(mem::VirtualFromPhysical(R32(res+4)),SurfaceBytes(res));
        }
        GUEST_ORIG(Lock2DSurface)(ctx,base);return;
    }
    TEMP_XBE_HLE_ZONE("Native surface lock");
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    NativeSurfaceLockServices io;
    if(!IMAGE_NATIVE_SURFACE_LOCK || !g_backend || gpu::g_extension ||
       !xdk::ExecuteNativeSurfaceLock(ctx,SYM(Lock2DSurface),IMAGE_NATIVE_SURFACE_FORMAT_TABLE,io)) {
        LOGE("native surface lock rejected binding=%u backend=%u extension=%u primitive=%u push=%08X sp=%08X",
            unsigned(IMAGE_NATIVE_SURFACE_LOCK),unsigned(g_backend!=nullptr),unsigned(gpu::g_extension!=nullptr),g_im_prim,g_push_begin,ctx.esp);
        if(uint64_t(ctx.esp)+28<=UINT32_MAX&&io.Mapped(ctx.esp,28)) {
            const uint32_t res=R32(ctx.esp+4);
            LOGE("native surface lock args resource=%08X face=%u level=%u locked=%08X rect=%08X flags=%08X",res,R32(ctx.esp+8),R32(ctx.esp+12),R32(ctx.esp+16),R32(ctx.esp+20),R32(ctx.esp+24));
            if(uint64_t(res)+20<=UINT32_MAX&&io.Mapped(res,20))
                LOGE("native surface lock header common=%08X data=%08X format=%08X size=%08X",R32(res),R32(res+4),R32(res+12),R32(res+16));
        }
        throw std::runtime_error("Native-only surface lock is unsupported for this binding or request");
    }
    LOG_FIRST(4,"d3d: native surface lock completed without original library execution");
}
// Native surface lock boundary end.

struct NativeResourceAccessServices {
    uint32_t Read(uint32_t address){return R32(address);}
    void Write(uint32_t address,uint32_t value){W32(address,value);}
    void Rewind(uint32_t cursor) {temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::ResourceRewind,cursor);
        SetDev(kDevPush,cursor);SetDev(kDevThreshold,g_scratch_push+g_scratch_size-0x1000);g_walk=cursor;
    }
    void Publish(uint32_t end){temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::ResourcePublish,end);SetDev(kDevPush,end);g_walk=end;}
    uint32_t Wait(X86Context&,uint32_t resource,uint32_t,uint32_t) {
        g_backend->WaitResource(resource);
        return 0; // Current native BlockOnTime ABI result; no guest time cast.
    }
};
bool TryNativeResourceDataAccess(X86Context&ctx,uint32_t entry,uint32_t wait_entry,const char** reason=nullptr) {
    auto reject=[&](const char* why){if(reason)*reason=why;return false;};
    if(!g_backend)return reject("native backend unavailable");
    if(gpu::g_extension)return reject("external graphics extension");
    if(g_push_begin)return reject("open push reservation");
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    // This automatically recognized shape reads offsets0,4 and44. A different
    // layout is not guessed or sent to the original packet writer in native mode.
    if(kDevPush!=0||kDevThreshold!=4||XDK_CDevice_Size<48)return reject("device layout");
    if(g_im_prim)return reject("open immediate primitive");
    const uint32_t stack=ctx.esp;
    if(!temp_recomp::InlineSpan(stack,12))return reject("argument frame");
    if(R32(kDevicePtr)!=kDevice)return reject("device identity");
    const uint32_t resource=R32(stack+4),flags=R32(stack+8);
    temp_recomp::ResourceDataAccessRequest request{stack,resource,flags,kDevice,XDK_CDevice_Size,kDevicePtr,
        Dev(kDevPush),Dev(kDevThreshold),g_walk,g_scratch_push,g_scratch_size,
        entry+29,entry+62,wait_entry+36,wait_entry+51};
    auto plan=temp_recomp::PlanResourceDataAccess(request,[](uint32_t a){return mem::PhysicalFromVirtual(a);});
    if(!plan)return reject("resource,stack,device or reservation span");
    const uint32_t common=R32(resource);
    if((common&0x70000)!=0 || !(common&0xffff))return reject("non-vertex or unowned resource");
    // Drain real effects BEFORE consuming the admitted omitted reservation and
    // before a resource wait. No native transaction writes have happened yet.
    if(g_walk!=request.cursor)Walk(request.cursor);
    if(g_walk!=request.cursor||Dev(kDevPush)!=request.cursor||Dev(kDevThreshold)!=request.threshold||
       g_scratch_push!=request.scratch||g_scratch_size!=request.scratch_bytes||g_im_prim||
       R32(kDevicePtr)!=kDevice||R32(resource)!=common)return reject("state changed during pending-work drain");
    NativeResourceAccessServices io;
    temp_recomp::CommitResourceDataAccess(ctx,*plan,io);
    static bool logged=false;
    if(!logged){LOGI("d3d: native resource data access committed; vertex buffer, native resource retirement, no packet encoding");logged=true;}
    return true;
}
#if HAS_TEMP_ResourceDataAcquire && HAS_TEMP_ResourceDataAcquireWait
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_ResourceDataAcquire));
X86_FUNC(GUEST(TEMP_ResourceDataAcquire)) {
    // Resource access can block. End borrowed producer scopes before either path.
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    const auto policy=temp_recomp::RuntimeResourceAccessPolicy();
    if(policy==temp_recomp::ResourceAccessPolicy::Reference){
        if(diag::Perf())temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::ResourceAccessFallbackCalls);
        GUEST_ORIG(TEMP_ResourceDataAcquire)(ctx,base);return;
    }
    const char* reason="unclassified admission failure";
    if(!TryNativeResourceDataAccess(ctx,SYM(TEMP_ResourceDataAcquire),SYM(TEMP_ResourceDataAcquireWait),&reason))
        throw std::runtime_error(std::string("Native-only resource data access is unsupported: ")+reason);
    if(diag::Perf())temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::NativeResourceAccessCalls);
}
#endif

HLE_STDCALL(D3DDevice_EndPush, 1) {
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    if(diag::Perf())temp_recomp::RecordSourceGraphics(temp_recomp::SourceGraphicsMetric::EndPushCalls);
    HleScope hle;
    constexpr uint32_t kBeginEnd = 0x17FC, kInlineArray = 0x1818;
    static std::vector<uint32_t> vertices;
    uint32_t prim = 0;
    for (uint32_t p = g_push_begin, end = a[0]; g_push_begin && p + 4 <= end;) {
        // vertex shader constants, same packet as in Walk (see there)
        if (R32(p) == kVscPush && p + 12 <= end) {
            ReadNativeReturnData(p,12);
            uint32_t reg = R32(p + 4), hdr = R32(p + 8), n = hdr >> 18;
            if ((hdr & 0x1FFC) == kVscMethod && p + 12 + n * 4 <= end) {
                ReadNativeReturnData(p+12,n*4);
                PrepareNativeReturnCentre();
                StoreVsConstants(reg, n, p + 12);
                g_inline_constants.Observe(reg,n);
                TEMP_XBE_CONSTANT_CONSUME(p+8,hdr,n,2u);
                p += 12 + n * 4;
                continue;
            }
        }
        const xdk::MethodPacket packet{R32(p)};
        const uint32_t head = packet.header, method = packet.Method(), n = packet.WordCount();
        p += 4;
        if (!packet.Fits(end - p)) {  // anything but a method header
            LOG_FIRST(8, "d3d: EndPush stops at command %08X, %u bytes before the end", head, end - p);
            break;
        }
        if(prim&&((method>=0xb80&&method<0xc00)||method==0x1ea4))throw std::invalid_argument("EndPush constants changed during a primitive");
        if(TryInlineConstantPacket(head,p,n)){if(method!=0x1ea4)TEMP_XBE_CONSTANT_CONSUME(p-4,head,n,2u);p+=n*4;continue;}
        if (TryApplyInlineSurfacePair(head, p, prim != 0)) {p += 24;continue;}
        for (uint32_t i = 0; i < n; i++, p += 4) {
            uint32_t m = packet.MethodAt(i), v = R32(p);
            if (m == kInlineArray) {
                if (prim) vertices.push_back(v);
            } else if (!(head & 0xe000) && xdk::InlineClear::Method(m)) {
                g_inline_clear.Apply(g_compat_simple, m, v, prim != 0, SubmitInlineClear);
            } else if (m != kBeginEnd) {
                SetSimple(m, v);
            } else if (v) {
                prim = v;
                vertices.clear();
            } else if (prim) {
                uint32_t stride = VertexBytes(), bytes = uint32_t(vertices.size()) * 4;
                if (stride && bytes % stride == 0) DrawUp(prim, bytes / stride, vertices.data(), stride);
                else LOG_FIRST(8, "d3d: EndPush primitive %u dropped, %u bytes of vertices of %u", prim, bytes, stride);
                prim = 0;
            }
        }
    }
    g_push_begin = 0;
    ScratchPush();
    return a[0];
}

// frame buffer compression tiles are the console's memory controller's business
namespace {
xdk::TileMemoryLayout5849 NativeTileMemoryLayout(){
    XDK_REQUIRE("native tile memory",XDK_KEY(Tile_RecordVersion),XDK_KEY(CDevice_Size),
        XDK_KEY(CDevice_Tiles),XDK_KEY(CDevice_TileController),XDK_KEY(Tile_Count),XDK_KEY(Tile_Size));
    const xdk::TileMemoryLayout5849 layout{XDK_Tile_RecordVersion,XDK_CDevice_Size,
        XDK_CDevice_Tiles,XDK_CDevice_TileController,XDK_Tile_Count,XDK_Tile_Size};
    return layout;
}
struct NativeTileMemoryHost {
    static auto AcquireBacking() { return mem::BackingLease{}; }
    static uint32_t VirtualAddress(uint32_t physical) { return mem::VirtualFromPhysical(physical); }
    static xdk::TileRecord5849 ReadRecord(uint32_t address) {
        xdk::TileRecord5849 record;
        std::memcpy(record.data(), HostPtr(address), sizeof(record));
        return record;
    }
    static void WriteRecord(uint32_t address, const xdk::TileRecord5849& record) {
        std::memcpy(HostPtr(address), record.data(), sizeof(record));
    }
    static void RequireOwnership() {
        if (!g_backend || !g_backend->SupportsMemoryRegions())
            throw std::logic_error("Required native tile-memory ownership unavailable");
    }
    static void Drain() { Walk(Dev(kDevPush)); }
    static void UpdateOwner(uint32_t slot, const gpu::MemoryRegion& region) {
        // Direct and threaded backends finish prior GPU work before replacing the allocation owner.
        g_backend->UpdateMemoryRegion(slot, region);
    }
};

}
X86_EXTERN_FUNC(GUEST_ORIG(D3DDevice_SetTile));
HLE_STDCALL(D3DDevice_SetTile, 2) {
    if constexpr (TEMP_SOURCE_DEVICE) {
        if constexpr (!HAS_D3DDevice_SetTile) {
            throw std::logic_error("Older tile CPU wrapper identity is unavailable;rescan this library");
        } else {
        // Keep the earlier library's CPU copy/clear and return convention.
        // Only its reviewed hardware driver calls use native ownership below.
        const auto stack = ctx.esp;
        GUEST_ORIG(D3DDevice_SetTile)(ctx, kernel::g_base);
        const auto result = ctx.eax;
        ctx.esp = stack;  // HLE return performs the original stdcall pop once.
        return result;
        }
    }
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    NativeTileMemoryHost host;
    xdk::SetTileMemory(NativeTileMemoryLayout(), kDevice, a[0], a[1], mem::kPhysicalSize, host);
    return 0;
}
#if HAS_TEMP_TileMemoryDisable
HLE_STDCALL(TEMP_TileMemoryDisable, 3) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    (void)a[2]; // Source depth-compression tag; PC compression belongs to its driver.
    NativeTileMemoryHost host;
    xdk::DisableTileMemory(NativeTileMemoryLayout(), kDevice, a[0], a[1], host);
    return 1;
}
#endif
#if HAS_TEMP_TileMemoryEnable
HLE_STDCALL(TEMP_TileMemoryEnable, 8) {
    temp_recomp::ProducerBatchLease<temp_recomp::GuestRecursiveMutex>::ReleaseForFallback(g_lock);
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    NativeTileMemoryHost host;
    xdk::EnableTileMemory(NativeTileMemoryLayout(), kDevice, a[1], a[0], a[2], a[3], a[4], mem::kPhysicalSize, host);
    return 1;
}
#endif

// the library's Begin pushes the start of the primitive, here it is opened
HLE_STDCALL(D3DDevice_Begin, 1) {
    XDK_REQUIRE("d3d", XDK_KEY(CDevice_Flags));
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    HleScope hle;
    Walk(Dev(kDevPush));CommitRequestedFog(ctx);
    temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::ImmediateBegin,a[0]);
    g_im_capture.Reset();
    g_im_prim = a[0];
    g_im_mask = 0;
    BeginImmediateRows();
    SetDev(XDK_CDevice_Flags, Dev(XDK_CDevice_Flags) | 0x800);
    return 0;
}
// the library's End pushes the end of the primitive, here it is drawn
HLE_STDCALL(D3DDevice_End, 0) {
    XDK_REQUIRE("d3d", XDK_KEY(CDevice_Flags));
    std::lock_guard<temp_recomp::GuestRecursiveMutex> lock(g_lock);
    HleScope hle;
    Walk(Dev(kDevPush));CommitRequestedFog(ctx);
    temp_recomp::QueueCaptureScope queue_capture(temp_recomp::QueueCaptureReason::ImmediateEnd,0);
    if(diag::Perf() && g_im_prim && !g_im_vertices.empty()) {
        using Metric=temp_recomp::SourceGraphicsMetric;
        const uint64_t vertices=ImmediateRowsCount(g_im_capture);
        uint64_t slots=0;for(unsigned slot=0;slot<16;++slot)slots+=(g_im_mask>>slot)&1;
        temp_recomp::RecordSourceGraphics(Metric::HleImmediateDraws);
        temp_recomp::RecordSourceGraphics(Metric::HleImmediateVertices,vertices);
        temp_recomp::RecordSourceGraphics(Metric::HleImmediatePackedWords,vertices*(g_im_capture.Active()?g_im_capture.RowWords():slots*4));
    }
    EndPrimitive();
    SetDev(XDK_CDevice_Flags, Dev(XDK_CDevice_Flags) & ~0x1800u);
    return 0;
}

namespace d3d {
// These API replacements have strong definitions in this translation unit.
// Another strong override is a link error. Image identities still must agree
// with every structurally recognized writer and its exact refill residue.
bool NativePrimitiveBindingsValid(std::span<const NativePrimitiveBinding>bindings){
    if(bindings.empty()||bindings.size()>4)return false;
    if((hle_abi_D3DDevice_Begin::map.mapped&&(hle_abi_D3DDevice_Begin::map.n!=1||hle_abi_D3DDevice_Begin::map.pops!=1||hle_abi_D3DDevice_Begin::map.loc[0]!=hle::stack))||
       (hle_abi_D3DDevice_End::map.mapped&&hle_abi_D3DDevice_End::map.pops)||
       (hle_abi_D3DDevice_MakeSpace::map.mapped&&hle_abi_D3DDevice_MakeSpace::map.pops))return false;
    for(auto b:bindings){bool found=false;switch(unsigned(b.kind)){
#if HAS_TEMP_InlineVertexAttribute2f
    case 0:found=b.entry==SYM(TEMP_InlineVertexAttribute2f)&&b.refill_return==SYM(TEMP_InlineVertexAttribute2f)+temp_recomp::kVertexAttributeWriterShapes[0].refill_operand+4;break;
#endif
#if HAS_TEMP_InlineVertexAttribute4f
    case 1:found=b.entry==SYM(TEMP_InlineVertexAttribute4f)&&b.refill_return==SYM(TEMP_InlineVertexAttribute4f)+temp_recomp::kVertexAttributeWriterShapes[1].refill_operand+4;break;
#endif
#if HAS_TEMP_InlineVertexAttribute4ub
    case 2:found=b.entry==SYM(TEMP_InlineVertexAttribute4ub)&&b.refill_return==SYM(TEMP_InlineVertexAttribute4ub)+temp_recomp::kVertexAttributeWriterShapes[2].refill_operand+4;break;
#endif
#if HAS_TEMP_InlineVertexAttributeColor
    case 3:found=b.entry==SYM(TEMP_InlineVertexAttributeColor)&&b.refill_return==SYM(TEMP_InlineVertexAttributeColor)+temp_recomp::kVertexAttributeWriterShapes[3].refill_operand+4;break;
#endif
    default:break;
    }if(!found)return false;}return true;
}
} // namespace d3d

static void RefreshNativeProjectionFixedProgram(uint16_t precision){RefreshNativeFvfSystem(precision);}

// Generated whole producer definitions share the native writer implementation TU.
// Normal/experimental selection and original guest/override semantics stay intact.
#if IMAGE_NATIVE_GATHER_COLOCATED_OWNER_COUNT
#include "image_native_gather_owners.inc"
#endif

#include "xdk/uniform_call_capture.inc"
#include "xdk/push_buffer_plain.inc"

#include "device_release_host.inc"
#include "device_release_3925.inc"
#include "device_teardown_5849.inc"
