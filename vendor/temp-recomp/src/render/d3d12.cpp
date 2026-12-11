/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// D3D12 renderer carried forward from the project's bundled runtime/gpu/d3d12.cpp.
#include "geometry_source_census.h"
#include "content_hash.h"
#include "geometry_source_cache.h"
#include "vertex_input_census.h"
// The title's Direct3D 8 calls drawn with Direct3D 12
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include "d3d12_geometry_arena.h"

#include <algorithm>
// Parked waits (Park) block as the library's own waits for the GPU and the display do: with one guest processor
// (guest_cpu.h) other guest threads run meanwhile. Tracking builds also park guest writes there.
#include "../runtime/core/guest_execution_scope.h"
#include "xbox_raster_coverage.h"
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <bit>
#include <cstring>
#if defined(__SSSE3__)
#include <tmmintrin.h>
#endif
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include <imgui.h>
#include <backends/imgui_impl_dx12.h>
#include <backends/imgui_impl_win32.h>
#include "d3d12_ui_renderer.h"

#include "d3d12_backend.h"
#include "d3d12_host.h"
#include "../runtime/core/diag.h"
#include "../runtime/frame_pause.h"
#include "../runtime/pause_menu.h"
#include "pause_overlay.h"
#include "../runtime/shutdown_state.h"
#include "../runtime/core/log.h"
#include "gpu_completion_wait_hint.h"
#include "../profiling/native_trace.h"
#include "d3d12_timestamps.h"
#include "d3d12_frame_observation.h"
#include "../profiling/host_heap_observation.h"
#include "d3d12_visibility_reports.h"
#include "d3d12_srv_table.h"
#include "d3d12_srv_attachments.h"
#include "d3d12_exact_srv_table.h"
#include "d3d12_draw_bindings.h"
#include "native_shader_bytecode.h"
#include "d3d12_descriptor_addresses.h"
#include "d3d12_pipeline_elements.h"
#include "d3d12_graphics_pipelines.h"
#include "d3d12_fullscreen_pipelines.h"
#include "d3d12_unscaled_present.h"
#if __has_include("unscaled-present-vs.generated.h") && __has_include("unscaled-present-ps.generated.h")
#include "unscaled-present-vs.generated.h"
#include "unscaled-present-ps.generated.h"
#endif
#if __has_include("fullscreen-blit-vs.generated.h") && __has_include("fullscreen-blit-ps.generated.h")
#include "fullscreen-blit-vs.generated.h"
#include "fullscreen-blit-ps.generated.h"
#endif
#include "d3d12_gamma_ramp.h"
#include "d3d12_graphics_root_signature.h"
#include "d3d12_texture_residency.h"
#include "d3d12_texture_allocation_pair.h"
#include "d3d12_feedback_copy.h"
#include "d3d12_feedback_region.h"
#include "d3d12_resource_transitions.h"
#include "d3d12_reclaimed_texture_reuse.h"
#include "texture_cache_retirement.h"
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
#include "d3d12_ordered_geometry.h"
#include "ordered_geometry_reservation.h"
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
#include "d3d12_indexed_packer.h"
#include "indexed_packer_tails.generated.h"
#include "indexed_shared_upload_enabled.h"
#endif
#endif
#include "native_geometry/record.h"
#include "queued_producer_geometry.h"
#include "native_geometry/unit_coordinates.h"
#include "target_snapshot.h"
#include "d3d12_target_transfer.h"
#include "d3d12_target_clear.h"
#include "d3d12_depth_pack.h"
#include "fixed_depth_publication.h"
#include "guest_depth_seed.h"
#include "f24_draw_shader.h"
#include "native_recording.h"
#include "native_frame_archive.h"
#include "native_capture_values.h"
#include "native_draw_history.h"
#include <fstream>
#include "d3d12_srv_history.h"
#include "d3d12_srv_arena.h"
#include "d3d12_completed_srv_spill.h"
#include "d3d12_srv_frame_storage.h"
#include "d3d12_sampler_arena.h"
#include "d3d_shader_cache.h"
#include "shader_prepare_queue.h"
#include "queued_draw_shader_preparation.h"
#include "d3d_shader_prepare.h"
#include "source_graphics_traffic.h"
#include "uniform_caller_observer.h"
#include "producer_batch_traffic.h"
#include "../runtime/physical_allocation_lifetime.h"
#include "d3d12_upload.h"
#include "upload_budget.h"
#include "d3d12_frame_storage.h"
#include "d3d12_fullscreen_commands.h"
#include "visibility_submission_policy.h"
#if __has_include("linear-present-vs.generated.h") && __has_include("linear-present-ps.generated.h")
#include "linear-present-vs.generated.h"
#include "linear-present-ps.generated.h"
#endif
#include "d3d12_render_target.h"
#include "d3d12_render_target_view.h"
#include "target_reclamation.h"
#include "d3d12_target_descriptors.h"
#include "d3d12_upload_pages.h"
#include "d3d12_texture_upload_tail.h"
#include "d3d12_shared_upload_arena.h"
#include "d3d12_upload_spare.h"
#include "d3d12_vertex_upload.h"
#include "d3d12_bgra_upload.h"
#include "command_palette_uploads.h"
#include "completed_upload_owner.h"
#include "d3d_constant_reads.h"
#if TEMP_RECOMP_BUILD_DXC_SHADERS
#include "dxc_shader_compiler.h"
#endif
#include "d3d_shader_bindings.h"
#include "xbox_vertex_constants.h"
#include "d3d12_small_texture_pool.h"
#include "d3d12_display.h"
#include "d3d12_hdr_composite.h"

#if !TEMP_RECOMP_LINK_D3D12_BOOTSTRAP
#include "d3d12_bootstrap.cpp"
#endif
#include "native_image_usage.h"
#include "diagnostic_clock.h"
#include "image_rows.h"
#include "d3d12_texture_2d_footprints.h"
#include "d3d12_sampled_texture.h"
#include "image_view.h"
#include "surface_rows.h"
#include "surface_snapshot_storage.h"
#include "surface_overlay_upload.h"
#include "late_readback_slots.h"
#include "d3d12_readback_mapping.h"
#include "surface_storage_copy.h"
#include <memory>
#include "d3d12_queue_fence.h"
#include "bound_gpu_work_wait.h"
#include "d3d12_command_recording.h"
#include "d3d12_completion_retirement.h"
#include <stdexcept>
#include "native_graphics_backend.h"
#include "snapshot_storage.h"
#include "surface_image.h"
#include "d3d12_draw_pipeline_key.h"
#include "d3d12_extension.h"
#include "native_shader_state.h"
#include "d3d12_texture_array_cohorts.h"
#include "d3d12_decoded_texture_slots.h"
#include "d3d12_palette_preparation.h"
#if __has_include("packed-palette-mip-chain.generated.h")
#include "packed-palette-mip-chain.generated.h"
#define TEMP_RECOMP_PREBUILT_PACKED_PALETTE_MIP_CHAIN 1
#endif
#if __has_include("packed-palette-128.generated.h")
#include "packed-palette-128.generated.h"
#define TEMP_RECOMP_PREBUILT_PACKED_PALETTE_128 1
#endif
#include "d3d12_encoded_texture_page.h"
#if __has_include("decode-array-fast.generated.h") && __has_include("decode-array-reference.generated.h")
#include "decode-array-fast.generated.h"
#include "decode-array-reference.generated.h"
#define TEMP_RECOMP_PREBUILT_ARRAY_DECODER 1
#endif
#include "native_vertex_fetch.h"
#include "encoded_image_reader.h"
#include "d3d12_palette_expand.h"
#if __has_include("decode-expand-fast.generated.h") && __has_include("decode-expand-reference.generated.h")
#include "decode-expand-fast.generated.h"
#include "decode-expand-reference.generated.h"
#endif
#include "texture_decode_allocation_cache.h"
#if __has_include("decode-image-fast.generated.h") && __has_include("decode-image-reference.generated.h")
#include "decode-image-fast.generated.h"
#include "decode-image-reference.generated.h"
#define TEMP_RECOMP_PREBUILT_IMAGE_DECODER 1
#endif
#include "xbox_texture_memory.h"
#include "xbox_texture_header.h"
#include "xbox_legacy_surface_copy.h"
#include "vertex_assembly.h"
#include "compact_vertex_streams.h"
#include "draw_constant_upload_reuse.h"
#include "xbox_shader_hash.h"
#include "queued_constant_upload.h"
#include "bounded_vertex_constants.h"
#include "native_indexed_strip_batch.h"
#ifndef TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#define TEMP_RECOMP_PRODUCER_INPUT_CAPTURE 0
#endif
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "native_input_definitions.h"
#include "draw_input_outcome.h"
#include "geometry_input_capture.h"
#include "late_readback_input_capture.h"
#endif

#include "d3d12_stage_sampler.h"
#include "d3d12_sampler_table_selection.h"
#include "target_frame_usage.h"
#include "inline_constant_control.h"
#include "sampled_texture_backing.h"
#include "direct_image_signature_reuse.h"
#include "guest_image_backing.h"

using Microsoft::WRL::ComPtr;

#include "retained_gpu_target.h"

namespace gpu {

namespace {

constexpr int kFrames = 3;
constexpr int kRegularUploadOwners = 2;
constexpr uint64_t kStaleFrames = 8;  // frames a target may go unused and still be read back
constexpr uint32_t kSrvCount = 3 * 32768;
constexpr uint32_t kInitialSamplerCount = 256;
constexpr uint32_t kSamplerCount = 2048;
constexpr uint32_t kRtvCount = 1024;
constexpr uint32_t kDsvCount = 256;
constexpr DXGI_FORMAT kBgra = DXGI_FORMAT_B8G8R8A8_UNORM;
// a signed blend draw's copy of its target (EnterSignedBlend): the bytes / 255, with room below 0 and above 1
constexpr DXGI_FORMAT kSignedBlendFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

// perf diagnostic: where a frame's time goes, logged once a second with diag::Perf
// Reasons describe the host operation that requires completion, not GPU work type.
enum class GpuWaitReason : unsigned {
    ExplicitFlush, UploadDrain, Resize, Readback, Capture, DisplayChange, FrameReuse, DeviceFence, Count
};
constexpr const char* kGpuWaitNames[] = {
    "explicit-flush", "upload-drain", "resize", "readback", "capture", "display-change", "frame-reuse", "device-fence"
};
static_assert(std::size(kGpuWaitNames) == unsigned(GpuWaitReason::Count));
struct GpuWaitMetrics {
    uint64_t calls = 0;
    double milliseconds = 0, longest_ms = 0;
    uint64_t probe_timeouts=0,probe_ready_after_timeout=0,refresh_hints=0;
    uint64_t spin_attempts=0,spin_checks=0,spin_completed=0,spin_exhausted=0,event_waits=0;
};
using PerfClock = std::chrono::steady_clock;
double PerfMs(PerfClock::time_point t) {
    return std::chrono::duration<double, std::milli>(PerfClock::now() - t).count();
}
struct Perf {
    GpuWaitMetrics gpu_waits[unsigned(GpuWaitReason::Count)]{};
    uint64_t empty_flush_reuses=0;
    uint64_t native_submissions=0,visibility_ends=0,visibility_read_submissions=0,visibility_wait_submissions=0;
    uint64_t constant_bytes = 0, constant_full_bytes = 0;
    uint64_t direct_tex_levels = 0, direct_tex_bytes = 0;
    uint64_t native_palette_reads = 0;
    uint64_t native_images=0,native_image_targets=0,native_surface_targets=0;
    uint64_t typed_gpu_draws=0,typed_gpu_storage_bytes=0;
    uint64_t native_surface_uploads=0,native_surface_upload_skips=0,surface_upload_fallbacks=0;
    uint64_t native_cpu_copies=0,native_gpu_copies=0,native_copy_skips=0,reference_copies=0;
    // milliseconds
    double draw = 0;
    double validation = 0; // Preliminary native input checks, outside draw.
    double assemble = 0;
    double bind = 0;
    double sig = 0;
    double texup = 0;
    double compile = 0;
    double clear = 0;
    double copy = 0;
    double present = 0;
    double wait = 0;
    double swap = 0;
    double sync = 0;
    // of draw: targets, shader/pso lookup, constants, views/samplers, geometry upload + draw call
    double tgt = 0;
    double pso = 0;
    double consts = 0;
    double views = 0;
    double view_srv = 0, view_uv = 0, view_samplers = 0, view_tables = 0, view_dynamic = 0;
    double geom = 0;
    double geom_resident=0,geom_describe=0,geom_reserve=0,geom_evict=0,geom_pack=0,geom_metadata=0,geom_commands=0;
    // counts and bytes
    uint64_t draws = 0;
    uint64_t host_draws = 0, host_bytes = 0;
    uint64_t verts = 0;
    uint64_t upload = 0;
    uint64_t overflow = 0;
    uint64_t upload_peak = 0;
    uint64_t sigs = 0;
    uint64_t sig_bytes = 0;
    uint64_t texups = 0;
    uint64_t texup_bytes = 0;
    uint64_t newtex = 0;
    uint64_t targets = 0;
    uint64_t rtups = 0;
    uint64_t shrinks = 0;
    uint64_t syncs = 0;
    uint64_t psos = 0;
    uint64_t native_vertex_program_draws=0,source_vertex_program_draws=0;
    uint64_t native_vertex_layout_draws=0,source_vertex_layout_draws=0;
    uint64_t shaders = 0;
    uint64_t shader_disk_hits = 0;
    uint64_t raw = 0;
    uint64_t lates = 0;
    uint64_t srv_hits = 0, srv_misses = 0;
    uint64_t sampler_table_hits=0,sampler_table_misses=0;
};
Perf g_perf;
using PerfTimer = temp_recomp::DiagnosticClock<PerfClock>;
using PerfStamp = PerfTimer::Stamp;
bool PerfTimingOn() {
    static const bool enabled = temp_recomp::DiagnosticTimingRequested(
        diag::Perf(), std::getenv("TEMP_RECOMP_FORCE_PERF_TIMING"));
    return enabled;
}
PerfStamp PerfStart() { return PerfTimer::Start(PerfTimingOn()); }
void PerfAdd(double& output, PerfStamp stamp) { PerfTimer::Add(output, stamp); }
struct PerfScope : PerfTimer::Scope {
    explicit PerfScope(double& output) : PerfTimer::Scope(output, PerfTimingOn()) {}
};

#if defined(TEMP_RECOMP_PROFILE_DRAW_PHASES) && defined(TEMP_RECOMP_TRACY)
// Keep the normal draw path free of clock reads. The attached trace publishes
// one stage breakdown on the parent zone only for a slow draw.
template<class Publish>
class DrawPhaseSample {
public:
    enum Phase { Prepare, Targets, VertexShader, TextureBinding, Pipeline,
                 Constants, Views, Geometry, Finish, Count };

    explicit DrawPhaseSample(Publish publish) : publish_(publish), active_(TracyIsConnected) {
        if (!active_) return;
        has_cycles_ = QueryThreadCycleTime(GetCurrentThread(), &start_cycles_) != FALSE;
        start_ = last_ = PerfClock::now();
    }

    void Begin(Phase phase) noexcept {
        if (!active_) return;
        const auto now = PerfClock::now();
        durations_[phase_] = Nanoseconds(now - last_);
        last_ = now;
        phase_ = phase;
    }

    ~DrawPhaseSample() {
        if (!active_) return;
        const auto end = PerfClock::now();
        const auto elapsed = Nanoseconds(end - start_);
        if (elapsed < 100000) return;
        durations_[phase_] = Nanoseconds(end - last_);
        ULONG64 end_cycles;
        const bool valid = has_cycles_ && QueryThreadCycleTime(GetCurrentThread(), &end_cycles) &&
            end_cycles >= start_cycles_;
        // Thread-cycle readings are reported unchanged alongside the wall
        // spans. No assumption about a constant CPU frequency is needed.
        char text[256];
        char* next = text;
        const auto append = [&](uint64_t value) {
            if (next != text) *next++ = ' ';
            next = std::to_chars(next, text + sizeof(text), value).ptr;
        };
        append(valid ? end_cycles - start_cycles_ : 0);
        append(elapsed);
        for (auto value : durations_) append(value);
        publish_(text, static_cast<size_t>(next - text));
    }

private:
    static uint64_t Nanoseconds(PerfClock::duration duration) noexcept {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
    }

    Publish publish_;
    const bool active_;
    bool has_cycles_ = false;
    Phase phase_ = Prepare;
    ULONG64 start_cycles_ = 0;
    PerfClock::time_point start_{}, last_{};
    std::array<uint64_t, Count> durations_{};
};
#define TEMP_RECOMP_DRAW_PHASE_SAMPLE() \
    DrawPhaseSample draw_phase_sample([&](const char* text, size_t size) { TEMP_XBE_ZONE_TEXT(text, size); })
#define TEMP_RECOMP_DRAW_PHASE(phase) draw_phase_sample.Begin(decltype(draw_phase_sample)::phase)
#else
#define TEMP_RECOMP_DRAW_PHASE_SAMPLE() ((void)0)
#define TEMP_RECOMP_DRAW_PHASE(phase) ((void)0)
#endif

// Insert captures only with diag::CaptureDir set
bool CaptureOn() {
    if (diag::CaptureDir().empty()) LOG_FIRST(1, "capture: set XBE_CAPTURE_DIR");
    return !diag::CaptureDir().empty();
}

// XBE_CAPTURE_PROBE: clears and draws one capture probes at most, a placement aligned readback slot each
constexpr uint32_t kProbeSlots = 8192;
constexpr uint32_t kProbeSlotBytes = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;

// HDR output is FP16 scRGB (linear, BT.709 primaries, 1.0 = 80 nits), not 10 bit PQ with BT.2020 primaries. The game is
// 8 bit sRGB in BT.709: into scRGB it is decoded and multiplied, where PQ adds a primaries matrix and an encode, two more
// places for hues or tones to slip. And DWM takes scRGB to any display: one Windows runs in SDR shows its 0 to 1 and
// clips the rest (Microsoft, "Use DirectX with Advanced Color on high/standard dynamic range displays"), so the window
// dragged onto an SDR display shows a sane picture until the swap chain follows it, where a PQ swap chain is meant for
// HDR displays only. The cost, 8 bytes a pixel against 4, is one write a pixel a frame.
constexpr DXGI_FORMAT kHdrFormat = temp_recomp::D3D12HdrSwapChainFormat;




const char* const kHdrModeNames[] = {"off", "auto", "on"};


float Bits(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

void Color(uint32_t argb, float* o) {
#if defined(__SSSE3__)
    const auto argb_bytes = _mm_cvtsi32_si128(std::bit_cast<int32_t>(argb));
    const auto rgba = _mm_shuffle_epi8(argb_bytes,
        _mm_setr_epi8(2, -1, -1, -1, 1, -1, -1, -1, 0, -1, -1, -1, 3, -1, -1, -1));
    _mm_storeu_ps(o, _mm_div_ps(_mm_cvtepi32_ps(rgba), _mm_set1_ps(255.0f)));
#else
    o[0] = ((argb >> 16) & 255) / 255.0f;
    o[1] = ((argb >> 8) & 255) / 255.0f;
    o[2] = (argb & 255) / 255.0f;
    o[3] = (argb >> 24) / 255.0f;
#endif
}

// D3DBLEND, the console uses GL values
constexpr uint32_t kBlendDestColor = 0x306;  // D3DBLEND_DESTCOLOR

/* Source Blend enum conversion lives in the XDK adapter. */

// D3DBLENDOP, GL values
/* Source BlendOp enum conversion lives in the XDK adapter. */

// D3DCMP_NEVER 0x200 to D3DCMP_ALWAYS 0x207, D3D12's order from 1
D3D12_COMPARISON_FUNC Cmp(uint32_t v) {
    uint32_t n = v >= 0x200 && v <= 0x207 ? v - 0x200 : 7;
    return D3D12_COMPARISON_FUNC(n + 1);
}

// D3DSTENCILOP, GL values
/* Source StencilOp enum conversion lives in the XDK adapter. */

DXGI_FORMAT HostFormat(Host h) {
    switch (h) {
        case Host::BC1: return DXGI_FORMAT_BC1_UNORM;
        case Host::BC2: return DXGI_FORMAT_BC2_UNORM;
        case Host::BC3: return DXGI_FORMAT_BC3_UNORM;
        case Host::R32F: return DXGI_FORMAT_R32_FLOAT;
        default: return DXGI_FORMAT_B8G8R8A8_UNORM;
    }
}

constexpr uint32_t kFmtD16 = 0x2C;     // D3DFMT_D16
constexpr uint32_t kFmtLinD16 = 0x30;  // D3DFMT_LIN_D16

// TexInfo::shadow of a depth texture
uint8_t ShadowDepthKind(uint32_t format) {
    if (temp_recomp::IsF24Depth(format)) return kF24ShadowDepth;
    return format == kFmtD16 || format == kFmtLinD16 ? 2 : 1;
}

// bytes per row of a 32 bit surface in guest memory, rounded to 64
uint32_t GuestPitch(uint32_t width) { return (width * 4 + 63) & ~63u; }

// A read-back writes GuestPitch(gw) rows of gh into guest memory. Targets are found by address alone, so a smaller
// surface the title allocated where a freed target lived would take the old target's size: refused when the title's
// own size for the surface is smaller. size 0 is unknown (a swizzled container) and is written as before.
bool ReadBackFits(uint32_t data, uint32_t gw, uint32_t gh, uint32_t size) {
    uint64_t bytes = uint64_t(GuestPitch(gw)) * gh;
    if (!size || bytes <= size) return true;
    static std::mutex m;
    static std::unordered_set<uint32_t> refused;
    bool first;
    {
        std::lock_guard lock(m);
        first = refused.insert(data).second;
    }
    if (first) {
        LOG_FIRST(32, "d3d12: read-back of %08X refused, its %ux%u target needs %llu bytes, the surface has %u", data, gw,
                  gh, (unsigned long long)bytes, size);
    }
    return false;
}

// rows of a texture upload start D3D12_TEXTURE_DATA_PITCH_ALIGNMENT apart
uint32_t UploadPitch(uint32_t row_bytes) { return (row_bytes + 255) & ~255u; }

D3D12_RESOURCE_DESC BufferDesc(uint64_t bytes) {
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = bytes;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return bd;
}

using temp_recomp::Texture2DDesc;

// MemSig hashes a surface up to kSigWholeMax bytes whole, a bigger one as evenly spaced samples
constexpr uint32_t kSigWholeMax = 65536;
constexpr uint32_t kSigSamples = 64;
constexpr uint32_t kSigSampleBytes = 64;

uint64_t MemSig(const uint8_t* p, uint32_t total) {
    uint64_t sig = Hash(&total, sizeof(total));
    g_perf.sigs++;
    g_perf.sig_bytes += total <= kSigWholeMax ? total : kSigSamples * kSigSampleBytes;
    if (total <= kSigWholeMax) return Hash(p, total, sig);
    for (uint32_t i = 0; i < kSigSamples; i++) {
        const uint8_t* sample = p + uint64_t(total - kSigSampleBytes) * i / (kSigSamples - 1);
        sig = Hash(sample, kSigSampleBytes, sig);
    }
    return sig;
}

struct SurfaceMemoryPerf { uint64_t checks=0,signatures=0; std::atomic<uint64_t> writes{0}; } g_surface_memory_perf;
bool IsPackedColorBacking(const SurfaceCpuBacking& backing) noexcept {
    return backing.data && !backing.pitch;
}

bool TargetMirrorReleased(const Target& target) noexcept {
    return target.mirror_lifetime && target.mirror_lifetime->Released();
}

bool TargetBackingReclaimed(const Target& target) noexcept {
    return target.mirror_lifetime && target.mirror_lifetime->Reclaimed();
}

temp_recomp::SurfaceMemoryView TargetMemory(const Target& t) {
    if (IsPackedColorBacking(t.captured_memory)) return {};
    auto view=t.captured_memory.data?temp_recomp::SurfaceMemoryView{{t.captured_memory.data,t.captured_memory.bytes},t.captured_memory.pitch}:
        t.memory_source?t.memory_source->Capture(t.data,t.gw,t.gh,t.depth):temp_recomp::SurfaceMemoryView{};
    if(view.bytes.data() && !temp_recomp::ValidSurfaceRows(view,t.gw,t.gh))
        throw std::invalid_argument("Invalid target CPU memory view");
    return view;
}
// Backing publication and late-copy retirement belong to the backend.
uint64_t TargetEpoch(const Target& t) {
    if(!t.native_memory)return DirtyEpoch(t.data);
    ++g_surface_memory_perf.checks;
    return t.memory_source?t.memory_source->Epoch(t.data):0;
}
uint64_t TargetSignature(const Target& t, const temp_recomp::D3D12GuestMemory& guest) {
    const bool packed = IsPackedColorBacking(t.captured_memory);
    if (!t.native_memory && !packed) return MemSig(guest.Map(t.data), t.bytes);
    const std::span<const uint8_t> bytes = packed
        ? std::span<const uint8_t>{t.captured_memory.data, t.captured_memory.bytes}
        : std::span<const uint8_t>{TargetMemory(t).bytes};
    if (!bytes.data()) return 0;
    if (bytes.size() > UINT32_MAX) throw std::invalid_argument("Surface memory view exceeds signature limit");
    const uint32_t total = uint32_t(bytes.size());
    ++g_surface_memory_perf.signatures;++g_perf.sigs;
    g_perf.sig_bytes+=total<=kSigWholeMax?total:kSigSamples*kSigSampleBytes;
    return temp_recomp::SurfaceBytesSignature(bytes,total,
        [](const void*p,size_t n,uint64_t seed){return Hash(p,n,seed);},1469598103934665603ull);
}
bool NativeSurfaceReadBackFits(temp_recomp::SurfaceMemoryView view,uint32_t data,uint32_t w,uint32_t h,uint32_t size) {
    if(!temp_recomp::ValidSurfaceRows(view,w,h))return false;
    // Preserve the source-sized-allocation guard and its diagnostics unchanged.
    if(view.pitch==GuestPitch(w))return ReadBackFits(data,w,h,size);
    return !size || uint64_t(view.pitch)*h<=size;
}
bool TargetReadBackFits(const Target&t,uint32_t size) {
    if (IsPackedColorBacking(t.captured_memory)) return false;
    return t.native_memory?NativeSurfaceReadBackFits(TargetMemory(t),t.data,t.gw,t.gh,size):ReadBackFits(t.data,t.gw,t.gh,size);
}

// MemSig samples a big surface and misses small writes (XFONT text): after a Sync every byte is compared
bool Changed(const Target& t, const temp_recomp::D3D12GuestMemory& guest) {
    if (t.drawn || t.read.empty() || IsPackedColorBacking(t.captured_memory)) return false;
    if(t.native_memory)return temp_recomp::SurfaceRowsChanged(TargetMemory(t),t.gw,t.gh,t.read);
    uint32_t row = t.gw * 4;
    uint32_t pitch = GuestPitch(t.gw);
    const uint8_t* p = guest.Map(t.data);
    for (uint32_t y = 0; y < t.gh; y++) {
        if (std::memcmp(p + size_t(y) * pitch, &t.read[size_t(y) * row], row)) return true;
    }
    return false;
}

// a lock alone proves nothing, reads lock too: only changed bytes mean the CPU wrote it
struct SurfaceWriteRevision {
    uint64_t epoch;
    uint64_t signature;
};

std::optional<SurfaceWriteRevision> PendingCpuWrite(Target& target, const temp_recomp::D3D12GuestMemory& guest) {
    const auto epoch = TargetEpoch(target);
    if (epoch <= target.epoch) return std::nullopt;
    const auto signature = TargetSignature(target, guest);
    if (signature != target.sig || Changed(target, guest)) return SurfaceWriteRevision{epoch, signature};
    target.epoch = epoch;
    return std::nullopt;
}

class D3D12Backend;
using temp_recomp::D3D12GeometryArena;
struct D3D12GeometryResource final:temp_recomp::GeometryResource {
    D3D12Backend*owner;std::weak_ptr<const int>lifetime;DWORD thread;
    temp_recomp::GeometryStorageLayout storage;std::shared_ptr<D3D12GeometryArena>arena;
    std::shared_ptr<const temp_recomp::GeometryRanges::Lease>slice;bool unit_coordinates;
    bool producer_upload=false;size_t producer_metadata=0;
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
    std::shared_ptr<temp_recomp::D3D12OrderedGeometry> ordered_work;
    std::shared_ptr<const D3D12GeometryResource> ordered_retention;
#endif
    mutable uint64_t held_retention_epoch=0,last_use=0;
    D3D12GeometryResource(D3D12Backend*o,std::weak_ptr<const int>life,DWORD t,temp_recomp::GeometryStorageLayout layout,std::shared_ptr<D3D12GeometryArena>a,std::shared_ptr<const temp_recomp::GeometryRanges::Lease>allocation,bool uv):owner(o),lifetime(std::move(life)),thread(t),storage(std::move(layout)),arena(std::move(a)),slice(std::move(allocation)),unit_coordinates(uv){}
    bool Valid()const noexcept override{return !lifetime.expired();}
    const temp_recomp::GeometryStorageLayout&Storage()const noexcept override{return storage;}
    size_t MetadataBytes()const noexcept override{return sizeof(*this)+sizeof(temp_recomp::GeometryRanges::Lease)+producer_metadata;}
    size_t ProducerBytes()const noexcept override{return producer_upload?slice->Bytes():0;}
    temp_recomp::GeometryBacking ProducerBacking()const override{
        if(!producer_upload)return{};
        return {arena,arena->capacity+sizeof(D3D12GeometryArena)+arena->ranges->MetadataBytes()};
    }
    temp_recomp::GeometryBacking SharedProducerSlice() const noexcept override {
        return producer_upload && storage.IsIndexView() ?
            temp_recomp::GeometryBacking{slice,slice->Bytes()} : temp_recomp::GeometryBacking{};
    }
    bool UnitCoordinates()const noexcept override{return unit_coordinates;}
    std::shared_ptr<const temp_recomp::GeometryResource> IndexView(uint32_t first, uint32_t count) const override {
        if (!Valid()) throw std::logic_error("Native geometry index view outlived its device");
        auto view = std::make_shared<D3D12GeometryResource>(owner, lifetime, thread,
            storage.IndexView(first,count), arena, slice, unit_coordinates);
        view->producer_upload = producer_upload;
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
        view->ordered_work = ordered_work;
        view->ordered_retention = ordered_retention;
#endif
        return view;
    }
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
    D3D12GeometryResource(const D3D12GeometryResource& source,uint32_t first,uint32_t count,
                          std::shared_ptr<const D3D12GeometryResource> retention)
        : D3D12GeometryResource(source.owner,source.lifetime,source.thread,
            source.storage.IndexView(first,count),source.arena,source.slice,source.unit_coordinates) {
        ordered_work=source.ordered_work;
        ordered_retention=std::move(retention);
    }
    std::shared_ptr<const temp_recomp::GeometryRecord> CaptureIndexRecord(
        const std::shared_ptr<const temp_recomp::GeometryResource>& source,uint32_t first,uint32_t count,
        size_t limit,size_t dependency_bytes,std::span<const temp_recomp::GeometryBacking> shared) const override {
        if (!ordered_work || producer_upload || source.get()!=this || !source.use_count()) return {};
        if (!Valid()) throw std::logic_error("Native geometry index view outlived its device");
        auto retained=ordered_retention ? ordered_retention : std::static_pointer_cast<const D3D12GeometryResource>(source);
        return temp_recomp::GeometryRecord::CaptureInlineResource<D3D12GeometryResource>(
            limit,dependency_bytes,shared,*this,first,count,std::move(retained));
    }
#endif
    std::shared_ptr<const temp_recomp::GeometryRecord>Readback(size_t limit)const override;
};
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
class D3D12OrderedGeometryReservation final:public temp_recomp::OrderedGeometryReservation {
    D3D12Backend* owner_;
    std::weak_ptr<const int> lifetime_;
    temp_recomp::GeometryStorageLayout layout_;
    std::shared_ptr<D3D12GeometryArena> arena_;
    std::shared_ptr<const temp_recomp::GeometryRanges::Lease> slice_;
    temp_recomp::OrderedGeometryDispatch dispatch_;
    std::mutex seal_mutex_;
public:
    D3D12OrderedGeometryReservation(D3D12Backend* owner,std::weak_ptr<const int> lifetime,
        const temp_recomp::GeometryStorageLayout& layout,std::shared_ptr<D3D12GeometryArena> arena,
        std::shared_ptr<const temp_recomp::GeometryRanges::Lease> slice,
        const temp_recomp::OrderedGeometryDispatch& dispatch)
        :owner_(owner),lifetime_(std::move(lifetime)),layout_(layout),arena_(std::move(arena)),
         slice_(std::move(slice)),dispatch_(dispatch){}

    std::shared_ptr<const temp_recomp::GeometryRecord> Seal(
        std::shared_ptr<const std::vector<uint8_t>> input) override {
        const std::unique_lock lock(seal_mutex_,std::try_to_lock);
        if(!lock||!slice_||lifetime_.expired()||!input||input->size()!=dispatch_.input_bytes)return {};
        try {
            const temp_recomp::D3D12GeometryCompute::Slice target{
                arena_->res.Get(),slice_->Offset(),layout_.Bytes()};
            auto work = dispatch_.copy ?
                temp_recomp::D3D12OrderedGeometry::CreateCopy(std::move(input), target, slice_) :
                temp_recomp::D3D12OrderedGeometry::CreateShared(dispatch_.kernel, std::move(input),
                    target, slice_, dispatch_.constants, dispatch_.groups);
            if(!work)return {};
            auto output=std::make_shared<D3D12GeometryResource>(owner_,lifetime_,0,layout_,arena_,slice_,false);
            output->ordered_work=work;
            const std::array payloads{temp_recomp::GeometryRecord::SharedPayload{work,work->QueueBytes()}};
            auto result=temp_recomp::GeometryRecord::CaptureResource(std::move(output),
                temp_recomp::GeometryRecord::DefaultLimit,{},work->QueueBytes(),payloads);
            slice_.reset();
            arena_.reset();
            dispatch_.kernel.reset();
            return result;
        } catch(const std::bad_alloc&) {
            return {};
        }
    }
};
#endif
class D3D12GeometryUpload final:public temp_recomp::GeometryUpload,public std::enable_shared_from_this<D3D12GeometryUpload> {
    friend class D3D12Backend;
    D3D12GeometryResource resource_;bool sealed_=false;
public:
    D3D12GeometryUpload(D3D12Backend*owner,std::weak_ptr<const int>life,temp_recomp::GeometryStorageLayout layout,std::shared_ptr<D3D12GeometryArena>arena,std::shared_ptr<const temp_recomp::GeometryRanges::Lease>slice)
        :resource_(owner,std::move(life),0,std::move(layout),std::move(arena),std::move(slice),false){
        resource_.producer_upload=true;resource_.producer_metadata=sizeof(*this)-sizeof(resource_);
    }
    std::span<uint8_t>Buffer(unsigned n)override{
        if(sealed_||!resource_.Valid())throw std::logic_error("Native geometry upload sealed or expired");
        const auto&storage=resource_.storage;
        if(n>=storage.Shape().buffer_count)throw std::out_of_range("Native producer geometry buffer");
        return {resource_.arena->mapped+resource_.slice->Offset()+storage.BufferOffset(n),storage.Shape().buffers[n].bytes};
    }
    void SetUnitCoordinates(bool value)override{
        if(sealed_||!resource_.Valid())throw std::logic_error("Native geometry upload sealed or expired");
        if(value&&resource_.storage.Shape().native_fetch)throw std::invalid_argument("Packed input uses its existing coordinate policy");
        resource_.unit_coordinates=value;
    }
    std::shared_ptr<const temp_recomp::GeometryResource>Seal()override{
        if(sealed_||!resource_.Valid())throw std::logic_error("Native geometry upload sealed or expired");
        _mm_sfence(); // Complete write-combined producer stores before publication.
        sealed_=true;return {shared_from_this(),&resource_};
    }
};
using NativeArraySlice = temp_recomp::D3D12TextureArray::Slice;
static_assert(sizeof(temp_recomp::D3D12SrvAttachments::Attachment) == sizeof(void*) + sizeof(std::weak_ptr<const int>));
using temp_recomp::PackedPaletteMipLayout;
struct EncodedPaletteColours {
    std::shared_ptr<const PaletteVersion> colours;
    std::shared_ptr<temp_recomp::D3D12EncodedTexturePage> page;
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
};
struct EncodedPaletteImage {
    mutable std::shared_ptr<const EncodedPaletteColours> shared_colours;
    static constexpr unsigned max_levels = 8;
    PackedPaletteMipLayout layout = PackedPaletteMipLayout::Square256;
    unsigned MipCount() const noexcept { return layout == PackedPaletteMipLayout::Square128 ? 8 : 6; }
    // Encoded bytes are needed only until this version has standalone storage.
    mutable std::shared_ptr<temp_recomp::D3D12EncodedTexturePage> page;
    using MipPlans = std::array<temp_recomp::GpuImageDecodePlan, max_levels>;
    // The normal tiled layouts have immutable plans shared by all versions.
    // Forced mode can retain arbitrary linear pitches and mixed mip layouts.
    std::unique_ptr<const MipPlans> custom_plans;
    D3D12_GPU_VIRTUAL_ADDRESS source = 0;
    D3D12_GPU_VIRTUAL_ADDRESS palette = 0;

    std::span<const temp_recomp::GpuImageDecodePlan> Plans() const noexcept;

    // Only the serialized renderer sees the physical binding. A use that
    // needs a standalone texture materializes this exact immutable version.
    mutable ComPtr<ID3D12Resource> standalone;
    mutable uint64_t held_retention_epoch = 0;
};

template<unsigned BaseSide>
static constexpr EncodedPaletteImage::MipPlans MortonPalettePlans() noexcept {
    EncodedPaletteImage::MipPlans plans{};
    unsigned side = BaseSide;
    for (auto& plan : plans) {
        const auto bytes = side * side;
        // The Morton shader uses masks and ignores the linear row pitch.
        plan.constants = {side, side, uint32_t(temp_recomp::GpuImageEncoding::Palette8), 0,
                          (bytes - 1) & 0x55555555u, (bytes - 1) & 0xaaaaaaaau,
                          uint32_t(side > 1), 1};
        plan.source_bytes = bytes;
        plan.upload_bytes = ((bytes + 3u) & ~3u) + 1024;
        side = std::max(side >> 1, 1u);
    }
    return plans;
}

std::span<const temp_recomp::GpuImageDecodePlan> EncodedPaletteImage::Plans() const noexcept {
    static constexpr auto plans_128 = MortonPalettePlans<128>();
    static constexpr auto plans_256 = MortonPalettePlans<256>();
    const auto& plans = custom_plans ? *custom_plans :
        layout == PackedPaletteMipLayout::Square128 ? plans_128 : plans_256;
    return std::span(plans).first(MipCount());
}

struct D3D12ImageResource final:ImageResource {
    std::shared_ptr<const EncodedPaletteImage> encoded;
    mutable std::shared_ptr<NativeArraySlice> array_slice;
    mutable temp_recomp::D3D12SrvAttachments::Attachment srv_attachment;
    DWORD thread=0;
    uint32_t texture_identity = 0;
    uint64_t cache_key = 0;
    // Only the renderer accesses the physical representation. A change from
    // packed to full storage preserves this version's logical bytes and owners.
    mutable ComPtr<ID3D12Resource> res;
    mutable DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    mutable std::optional<temp_recomp::PaletteChannels> packed_palette;
    ImageDescription description;uint64_t layout=0;uint32_t levels=0;
    ImageSignature signature;std::shared_ptr<const PaletteVersion>palette;mutable uint64_t held_retention_epoch=0;
    // Usage is updated only by the renderer.
    mutable uint64_t texture_frame = 0;
    ImageSignature Signature()const noexcept override{return signature;}
    bool Level(uint32_t face,uint32_t level,std::vector<uint8_t>&scratch,temp_recomp::ImageRows&rows,bool&borrowed)const override;
};
enum class PendingImageUpload : uint8_t { None, Copy, Decode };

struct Tex {
    std::shared_ptr<const EncodedPaletteImage> encoded;
    std::shared_ptr<NativeArraySlice> array_slice;
    temp_recomp::SampledTextureBacking guest_backing;
    std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime> inline_backing;
    bool gpu_decoded=false;
    std::optional<temp_recomp::PaletteChannels> packed_palette;
    ComPtr<ID3D12Resource> res;
    temp_recomp::D3D12SrvSource srv_source;
    TextureDesc d;
    ImageDescription image;uint64_t image_layout=0,image_revision=0;uintptr_t image_reader=0;bool native=false;
    bool upload_failed = false;
    PendingImageUpload pending_upload = PendingImageUpload::None;
    bool reused_sampled_state = false;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    uint32_t levels = 1;
    uint64_t sig = 0;
    uint64_t write_epoch = 0;
    uint64_t frame = 0;
    uint64_t palette = 0;  // hash of the colours a P8 texture was decoded with
    uint8_t flags = 0;  // Extension::Decoded's
    std::shared_ptr<const D3D12ImageResource>image_resource;

    uint64_t UsageFrame() const noexcept {
        return image_resource ? image_resource->texture_frame : frame;
    }

    void SetUsageFrame(uint64_t used) noexcept {
        if (image_resource) image_resource->texture_frame = used;
        else frame = used;
    }
};

using PsoKey = temp_recomp::D3D12DrawPipelineKey;

// Blit's settings past the source and its rectangle
struct BlitOptions {
    bool gamma = false;       // through the gamma lookup
    bool alpha = false;       // the source's alpha, else 1
    uint32_t taps = 1;        // n x n box filter per pixel
    float mul = 1;            // colour scale
    DXGI_FORMAT rtv = kBgra;  // the target's format
    bool over = false;        // premultiplied over the target, which keeps its alpha
};

// Shrink's settings past the source and the size
struct ShrinkOptions {
    uint32_t taps = 1;
    // into: a copy from an earlier call to draw over again, in state into_state
    ID3D12Resource* into = nullptr;
    D3D12_RESOURCE_STATES into_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
    float mul = 1;
    float u_offset = 0;
    float u_scale = 1;
};

// a draw's four texture stages: BindStageTexturesAndTargets fills them, the constants, views and samplers read them
struct DrawTextures {
    static constexpr D3D12_SHADER_RESOURCE_VIEW_DESC DefaultView() noexcept {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        view.Texture2D.MipLevels = 1;
        return view;
    }
    TexInfo info[4] = {};
    D3D12_SHADER_RESOURCE_VIEW_DESC sv[4] = {DefaultView(), DefaultView(), DefaultView(), DefaultView()};
    ID3D12Resource* res[4];
    temp_recomp::D3D12SrvSource* sources[4] = {};
    bool rt[4] = {};            // stage samples a render target
    std::array<std::array<uint32_t,2>,4> target_extent{}; // guest texels actually retained by each target
    float f24_x_padding[4] = {}; // guest pixels on either side of a widened depth target
    float k[4] = {1, 1, 1, 1};  // Extension::Sample's k
    float wide[4] = {};         // host texels per console texel of a target read into a smaller one, 0 otherwise
    Target* shrink[4] = {};     // that target
    bool averaged[4] = {};      // the stage reads the target's console pixel average (ShrunkSource)

    void RebindPromotedPalette(int bound_stages, ID3D12Resource* previous, ID3D12Resource* expanded) noexcept {
        // The current and later slots do not have a resource binding yet.
        for (int i = 0; i < bound_stages; ++i) {
            if (res[i] != previous) continue;
            res[i] = expanded;
            sv[i].Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sv[i].Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        }
    }
};

// a draw's shaders: what they are made from, their cache keys, the hashes Compile returned and the compiled blobs
struct DrawShaders {
    const BoundedVertexConstants* bounded_bank = nullptr;
    const VertexConstantLayout* vc_layout=nullptr; // owned by the immutable State program, not a deduplicated shader blob
    bool prog = false;  // a vertex program, else the fixed function pipeline
    bool quad = false;
    bool signed_source = false;  // a signed blend equation: PixelKey::signed_source
    bool f24 = false;
    bool f24_bias = false;
    bool f24_rhw = false;  // under f24 the shader moves screen space vertices by the widened frame's offset
    bool fixed_transform = false;  // fixed function on untransformed vertices: the shader reads matrices and lights
    FixedKey fk;
    uint64_t vkey = 0;
    uint64_t vh = 0;
    uint64_t pkey = 0;
    uint64_t ph = 0;
    ID3DBlob* vs_code = nullptr;
    ID3DBlob* ps_code = nullptr;
    temp_recomp::ConstantReadPrefix vs_dc_reads{sizeof(DrawConstants), false};
    temp_recomp::ConstantReadPrefix ps_dc_reads{sizeof(DrawConstants), false};
    bool vs_texture_tables=true,ps_texture_tables=true;
    bool vs_vertex_constants=true,ps_vertex_constants=true;
};

// A native pixel program has immutable operations. Keep the fields that can
// change MakePixelKey's result when that program is bound for another draw.
struct NativePixelShaderInputs {
    enum Flag : uint8_t {
        Programmable = 1, AdjustModes = 2, Flat = 4, TwoSided = 8, Quad = 16, F24 = 32, F24Bias = 64, SignedSource = 128
    };
    uint64_t program_key = 0;
    TexInfo textures[4]{};
    PixelTextureModes modes;
    uint8_t alpha_kill = 0, projection = 0, flags = 0, reserved = 0;

    NativePixelShaderInputs() = default;
    NativePixelShaderInputs(const State& s, const TexInfo* bound, const DrawShaders& shader,
                            const PixelCombinerProgram* combiner) {
        std::memcpy(textures, bound, sizeof(textures));
        alpha_kill = s.fixed_pixel ? s.fixed_pixel->AlphaKillMask() : s.pixel_controls.alpha_kill_mask & 15;
        if (s.pixel_controls.shading == ShadingMode::Flat) flags |= Flat;
        if (s.pixel_controls.two_sided_lighting) flags |= TwoSided;
        if (shader.quad) flags |= Quad;
        if (shader.signed_source) flags |= SignedSource;
        if (shader.f24) flags |= F24;
        if (shader.f24_bias) flags |= F24Bias;
        if (combiner) {
            program_key = combiner->Key();
            modes = s.pixel_texture;
            flags |= Programmable;
            if (combiner->Description().adjust_texture_modes) flags |= AdjustModes;
        } else {
            const auto* fixed = NativeFixedPixelProgram(s);
            program_key = fixed->Key();
            projection = fixed->ProjectionMask(shader.prog);
        }
    }
};
static_assert(sizeof(NativePixelShaderInputs) == 32);

struct NativePixelShaderSelection {
    NativePixelShaderInputs inputs;
    ID3DBlob* code = nullptr; // Shader bytecode is owned by the native index until renderer destruction.
    uint64_t lookup_key = 0;
    uint64_t source_hash = 0;
    temp_recomp::ConstantReadPrefix draw_constant_reads{};
    bool texture_tables = true;
    bool vertex_constants = true;

    bool Load(const NativePixelShaderInputs& key, DrawShaders& shader) const {
        if (!code || std::memcmp(&inputs, &key, sizeof(inputs))) return false;
        shader.pkey = lookup_key;
        shader.ph = source_hash;
        shader.ps_code = code;
        shader.ps_dc_reads = draw_constant_reads;
        shader.ps_texture_tables = texture_tables;
        shader.ps_vertex_constants = vertex_constants;
        return true;
    }

    void Store(const NativePixelShaderInputs& key, const DrawShaders& shader) {
        inputs = key;
        code = shader.ps_code;
        lookup_key = shader.pkey;
        source_hash = shader.ph;
        draw_constant_reads = shader.ps_dc_reads;
        texture_tables = shader.ps_texture_tables;
        vertex_constants = shader.ps_vertex_constants;
    }
};

struct CompiledShader {
    ComPtr<ID3DBlob> code;
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    bool stable_strip_inputs = false;
#endif
    temp_recomp::ConstantReadPrefix dc_reads{sizeof(DrawConstants), false};
    bool texture_tables=true;
    bool vertex_constants=true;
};

// the render target's console size in pixels, or the depth buffer's without one
struct GuestExtent {
    uint32_t w;
    uint32_t h;
    float dx = 0;  // guest x of the console frame's left edge inside a widened frame, 0 for every other target
};

struct NativeRecordingControl {std::filesystem::path directory;bool started=false,finished=false;};
struct NativeRecordingCheck {bool same=false;size_t targets=0,compared_bytes=0,different_bytes=0,original_different_bytes=0;};
class D3D12Backend final : public Backend, public Context, public temp_recomp::ProducerPageSource, public QueuedDrawShaderPreparation,
                           public temp_recomp::BoundGpuWorkWait {
    friend struct D3D12ImageResource;
    friend struct D3D12GeometryResource;
public:
    explicit D3D12Backend(D3D12BackendServices services, std::unique_ptr<SamplerSource> source,
                          std::unique_ptr<PipelineSource> pipeline,
                          std::unique_ptr<SurfaceMemorySource> memory, std::unique_ptr<SurfaceUploadSource> uploads, std::unique_ptr<SurfaceCopySource> copies, std::unique_ptr<FragmentSource> fragments = {}, std::unique_ptr<FixedVertexSource> fixed = {}, std::unique_ptr<PixelSource> pixel = {}, bool attach_host_ui = true)
        : host_(services.host), host_bindings_(host_.Bindings()), guest_memory_(services.guest_memory),
          vertex_memory_(services.vertex_memory), fragment_source_(std::move(fragments)), fixed_vertex_source_(std::move(fixed)), pixel_source_(std::move(pixel)), sampler_source_(std::move(source)), pipeline_source_(std::move(pipeline)),
          surface_memory_source_(std::move(memory)), 
          surface_copy_source_(std::move(copies)), surface_upload_source_(std::move(uploads)),
          attach_host_ui_(attach_host_ui || host_bindings_.draw_overlay || !diag::CaptureDir().empty()) {}
    bool SupportsTargetSnapshots()const override{return !ext_&&!UsesSourceStateTables();}
    size_t TargetTransferBytes(const temp_recomp::TargetSnapshotDescription&)const override;
    std::shared_ptr<const temp_recomp::TargetSnapshot> ExportTarget(const Surface&,bool,size_t)override;
    bool SupportsPackedDepthReadback() const override;
    temp_recomp::GuestDepthReadback ReadGuestLinearDepth(const Surface&) override;
    void ImportTarget(const Surface&,std::shared_ptr<const temp_recomp::TargetSnapshot>,size_t)override;
    std::shared_ptr<temp_recomp::GeometryUpload>BeginGeometryUpload(const Assembled&)override;
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
    std::shared_ptr<temp_recomp::OrderedGeometryReservation>ReserveOrderedGeometry(
        const temp_recomp::GeometryStorageLayout&,const temp_recomp::OrderedGeometryDispatch&)override;
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    bool PlanCertifiedIndexedGeometry(const temp_recomp::IndexedPackerBindingRecipe& recipe,
        const temp_recomp::GeometryStorageLayout& layout, const temp_recomp::IndexedPackerGpuInput& input,
        temp_recomp::OrderedGeometryDispatch& dispatch) const noexcept override {
        return indexed_packers_.Plan(recipe, layout, input, GeometryArenaBytes, dispatch);
    }
#endif
#endif
    void BindGeometryRendererThread()override{geometry_renderer_thread_.store(GetCurrentThreadId(),std::memory_order_release);}
    bool SupportsRecordedGeometry()const override{return !ext_&&!UsesSourceStateTables();}
    bool SupportsGeometryReadback()const override{return SupportsRecordedGeometry();}
    std::shared_ptr<const temp_recomp::GeometryRecord>ExportGeometry(std::shared_ptr<const temp_recomp::GeometryRecord>geometry,size_t limit)override{
        if(!SupportsGeometryReadback()||!geometry)throw std::invalid_argument("Missing native geometry export");
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
        if(auto resident=std::dynamic_pointer_cast<const D3D12GeometryResource>(geometry->Resource());resident&&resident->ordered_work){
            if(resident->storage.Bytes()>limit)throw std::length_error("Native geometry readback budget");
            PrepareOrderedGeometry(resident);
        }
#endif
        return geometry->Resource()?geometry->Readback(limit):temp_recomp::CaptureGeometry(geometry->View(),limit);
    }
    void DrawRecordedGeometry(const State&s,uint32_t count,std::shared_ptr<const temp_recomp::GeometryRecord> geometry)override{
        if(!SupportsRecordedGeometry())throw std::logic_error("Recorded geometry requires a native state backend");
        if(!geometry||!count)throw std::invalid_argument("Missing recorded native geometry or shader count");
        DrawImpl(s,0,0,count,nullptr,nullptr,geometry);
    }
    Offer OfferProducerPages() noexcept override {
        if (!producer_pages_ready_.load(std::memory_order_acquire)) return {};
        return {&shared_upload_.ProducerPages(), geometry_resource_lifetime_};
    }

    std::shared_ptr<const temp_recomp::GeometryRecord> ReadQueuedPageGeometry(
        const temp_recomp::QueuedPageGeometry& geometry, size_t limit) override {
        if (!geometry.BelongsTo(*this) ||
            GetCurrentThreadId() != geometry_renderer_thread_.load(std::memory_order_acquire))
            throw std::logic_error("Queued geometry readback requires its owning renderer");
        const auto bytes = geometry.Storage().Bytes();
        if (bytes > limit) throw std::length_error("Queued geometry readback budget");
        ComPtr<ID3D12Resource> readback;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        const auto desc = BufferDesc(bytes);
        if (FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
                D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback))))
            throw std::runtime_error("Queued geometry readback allocation failed");
        auto& commands = *List();
        const auto address = KeepProducerRange(geometry);
        auto* source = shared_upload_.Resource();
        // KeepProducerRange owns the source through submission. The destination
        // also needs frame ownership if the completion wait fails.
        CurrentFrame().garbage.push_back(readback);
        commands.CopyBufferRegion(readback.Get(), 0, source, address - source->GetGPUVirtualAddress(), bytes);
        Submit(true,GpuWaitReason::Readback);
        void* mapped = nullptr;
        const D3D12_RANGE read{0,bytes}, written{0,0};
        if (FAILED(readback->Map(0,&read,&mapped))) throw std::runtime_error("Queued geometry map failed");
        std::unique_ptr<temp_recomp::GeometryCpuStorage> decoded;
        try { decoded = geometry.Storage().Unpack({static_cast<const uint8_t*>(mapped),bytes}); }
        catch (...) { readback->Unmap(0,&written); throw; }
        readback->Unmap(0,&written);
        return temp_recomp::GeometryRecord::CaptureCpu(std::move(decoded->mesh),limit);
    }

    ~D3D12Backend() override {
        producer_pages_ready_.store(false,std::memory_order_release);
        StopShaderPreparation();
        // Close any native work first,while all owners and query storage live.
        try{if(cl_&&queue_&&fence_&&(device_work_dirty_||visibility_reports_.Initialized()||!geometry_arenas_.empty()||gpu_timers_||ext_))Flush();}
        catch(const std::exception&e){LOGE("native visibility shutdown failed: %s",e.what());}
        try{StopCompletionRetirement();}
        catch(const std::exception&e){LOGE("native GPU completion shutdown failed: %s",e.what());if(gpu_retirement_)gpu_retirement_->Stop();}
        // Present and native helpers may enqueue work after the last command-list
        // fence. Drain the owned queue tail before releasing any GPU resources.
        // This shutdown-only marker is never a replacement for ordinary fences.
        try{if(queue_&&fence_){
            if(FAILED(fence_.Submit(*queue_.Get())))throw std::runtime_error("Native shutdown queue signal failed");
            WaitFence(fence_.Submitted(),GpuWaitReason::ExplicitFlush);
        }}catch(const std::exception&e){LOGE("native GPU shutdown queue drain failed: %s",e.what());}
        if (ui_renderer_.Attached()) {
            std::lock_guard lock(host_bindings_.overlay_lock);
            ui_renderer_.Detach();
        }
        geometry_resource_lifetime_.reset();
        image_resource_srvs_.Clear();
    }
    void StopShaderPreparation() override {
        std::lock_guard lifecycle(shader_prepare_lifecycle_);
        if(shader_prepare_stopped_.exchange(true,std::memory_order_acq_rel))return;
        if(auto* prepare=shader_prepare_ready_.load(std::memory_order_acquire)) {
            prepare->Stop();const auto s=prepare->Stats();
            LOGR("native shader preparation: accepted %llu duplicate %llu rejected %llu evicted %llu finished %llu used %llu waited %llu unavailable %llu peak_source_bytes %zu peak_result_bytes %zu",s.accepted,s.duplicates,s.rejected,s.evicted,s.finished,s.used,s.waited,s.unavailable,s.peak_source_bytes,s.peak_result_bytes);
        }
    }
    void PrepareVertexShader(const VertexShader&) override;
    uint64_t QueuedVertexShaderGeneration() const noexcept override {
        return vertex_shader_generation_.load(std::memory_order_relaxed);
    }
    void PrepareQueuedVertexShader(const State&,const temp_recomp::GeometryRecord&,uint32_t) noexcept override;
    bool QueuedDrawPreparationEnabled() const noexcept override;
    void PrepareQueuedDrawShader(const State&, uint32_t, uint32_t, const VertexBuffer*) noexcept override;
    bool RecordedStateMode(bool enabled) override;
    bool UsesSourceStateTables() const override {
        return uses_source_state_tables_;
    }
    void StateCaptured(const State& state, const StateChanges& changes) override;
    bool Init(uint32_t width, uint32_t height) override;
    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
               uint32_t stencil) override;
    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override;
    bool SupportsHostCopies()const override{return !ext_&&native_surface_memory_;}
    bool SupportsSourceCopies(const Surface&a,const Surface&b)const override{return SupportsHostCopies()&&(temp_recomp::CanCopySurfaceStorage(a.storage,b.storage)||(surface_copy_source_&&surface_copy_source_->CanCopy(a,b)));}
    void CopyHost(const Surface&,const Surface&,CopyRegions)override;
    bool SupportsHostSurfaceTargets() const override { return !ext_ && native_surface_memory_; }
    bool SupportsHostVertexPrograms() const override { return !ext_; }
    bool SupportsHostPixelCombiners() const override { return !ext_; }
    bool SupportsHostFixedPixels() const override { return !ext_; }
    bool SupportsHostVertexLayouts() const override { return !ext_; }
    bool SupportsHostImages() const override { return !ext_; }
    uint8_t SampledImageStages(const State&s)const override{
        // The process-wide policy and its first-use report initialize together.
        static const bool enabled = [this] {
            const bool selected = ElideNonSamplingImages();
            if (selected)
                LOGR("image usage backend: extension %u hooks %u source_tables %u",
                    unsigned(ext_ != nullptr), unsigned(g_shader_hooks != nullptr),
                    unsigned(UsesSourceStateTables()));
            return selected;
        }();
        return !ext_&&!g_shader_hooks&&!UsesSourceStateTables()&&enabled?NativeSampledImageStages(s):15;
    }
    bool SupportsHostPalettes() const override { return !ext_; }
    bool SupportsHostStreams() const override { return true; }
    // A leaf result resolver. Both the retirement worker and a producer peek
    // may finish it;one atomic owner consumes the native slot. Neither path
    // records GPU commands or calls guest code. Backend lifetime is owned by
    // the existing API caller and retirement shutdown joins before destruction.
    struct VisibilityDelivery final:temp_recomp::CompletionSink,gpu::VisibilityResultPoll {
        D3D12Backend*owner;VisibilityReport report;uint64_t target;
        std::shared_ptr<VisibilityResultState>result;std::atomic<unsigned>phase{0};
        VisibilityDelivery(D3D12Backend&o,VisibilityReport r,uint64_t fence,std::shared_ptr<VisibilityResultState>s):owner(&o),report(r),target(fence),result(std::move(s)){}
        ~VisibilityDelivery(){if(phase.load(std::memory_order_acquire)!=2)result->Fail();}
        void Resolve(bool success)noexcept{
            unsigned expected=0;if(!phase.compare_exchange_strong(expected,1,std::memory_order_acq_rel))return;
            TEMP_XBE_ZONE("Native visibility result resolution");
            TEMP_XBE_ZONE_ID(report.value);
            try{
                if(!success)throw std::runtime_error("Native query GPU completion failed");
                const auto completed=owner->fence_->GetCompletedValue();
                if(completed==UINT64_MAX||completed<target)throw std::runtime_error("Native query delivery preceded GPU completion");
                std::optional<VisibilityResult>value;
                {TEMP_XBE_ZONE("Native visibility result storage read");TEMP_XBE_ZONE_ID(report.value);
                 value=owner->visibility_reports_.Read(report,completed,true);}
                if(!value)throw std::runtime_error("Completed native query remained unavailable");
                {TEMP_XBE_ZONE("Native visibility result publication");TEMP_XBE_ZONE_ID(report.value);
                 result->Publish(*value);}
            }catch(...){result->Fail(std::current_exception());}
            phase.store(2,std::memory_order_release);
        }
        void TryComplete()noexcept override{
            if(phase.load(std::memory_order_acquire))return;
            const auto completed=owner->fence_->GetCompletedValue();
            if(completed==UINT64_MAX)Resolve(false);else if(completed>=target)Resolve(true);
        }
        bool Complete(uint64_t ticket,bool success)noexcept override{
            if(ticket!=1)return false;Resolve(success);return true;
        }
    };
    void EnsureCompletionRetirement(){
        if(ext_||gpu_retirement_stopped_)throw std::logic_error("Native result retirement requires an active owned queue");
        if(!gpu_retirement_){
            gpu_retirement_=std::make_unique<temp_recomp::D3D12CompletionRetirement>(fence_.Get());
            LOGR("native GPU completion retirement enabled:256slots,%zu bytes;actual-fence worker",sizeof(temp_recomp::D3D12CompletionRetirement));
        }
    }
    bool SupportsVisibilityDelivery()const override{return NativeVisibilityDeliveryEnabled()&&!ext_;}
    void QueueVisibilityResult(VisibilityReport report,std::shared_ptr<VisibilityResultState>result)override{
        QueueReservedVisibilityResult(report,VisibilityResultBinding::Claim(std::move(result)));
    }
    void QueueReservedVisibilityResult(VisibilityReport report,VisibilityResultBinding binding){
        TEMP_XBE_ZONE("Native visibility native binding");
        TEMP_XBE_ZONE_ID(report.value);
        try{
            if(!binding||!SupportsVisibilityDelivery()||!binding.Result()->Pending())throw std::logic_error("Native visibility delivery unsupported/reused");
            EnsureCompletionRetirement();
            if(visibility_reports_.NeedsSubmission(report))(void)InsertDeviceFence();
            const auto target=visibility_reports_.TransferDelivery(report);
            auto job=std::make_shared<VisibilityDelivery>(*this,report,target,binding.Result());
            {TEMP_XBE_ZONE("Native visibility fence binding");TEMP_XBE_ZONE_ID(target);
             binding.Attach(job);gpu_retirement_->Enqueue(target,{job,1});}
        }catch(...){binding.Fail(std::current_exception());throw;}
    }
    // Native recording observes the same real report before delivery consumes
    // its native slot. Keep capability stable across capture boundaries;the
    // source caller must never inspect the render worker's recorder pointer.
    bool SupportsOwnedVisibilityResults()const override{return SupportsVisibilityDelivery();}
    void EndVisibilityReportInto(VisibilityResultBinding binding)override{
        if(!SupportsOwnedVisibilityResults())throw std::logic_error("Owned visibility requires native result delivery");
        if(!binding||!binding.Result()->Pending())throw std::invalid_argument("Missing/past owned visibility result");
        const auto report=EndVisibilityReport();
        QueueReservedVisibilityResult(report,std::move(binding));
        // At most eight owned query submissions may retain this allocator's
        // upload/descriptor/geometry storage without actual GPU reclamation.
        // Default End/Complete APIs and their full Flush boundary are unchanged.
        if(completion_epoch_>=7){if(rotate_completion_storage_)RotateCompletionStorage();else Flush();}else ++completion_epoch_;
    }
    bool SupportsCompletionMarkers() const override { return !gpu_retirement_requested_ || !ext_; }
    bool AsyncCompletionMarkers() const override { return gpu_retirement_requested_ && !ext_; }
    bool SupportsSourceCompletions()const override{return !ext_;}
    void QueueSourceCompletion(temp_recomp::CompletionMarker marker)override{
        if(!SupportsSourceCompletions())throw std::logic_error("Native source completion has an external backend owner");
        QueueCompletionImpl(std::move(marker),true,true);
    }
    void QueueCompletion(temp_recomp::CompletionMarker marker) override {
        QueueCompletionImpl(std::move(marker),gpu_retirement_requested_);
    }
    void QueueCompletionImpl(temp_recomp::CompletionMarker marker,bool retire,bool source=false) {
        marker.Validate();
        try {
            if(!retire){Flush();marker.Complete(true);return;}
            EnsureCompletionRetirement();
            // An empty source marker can use the actual fence already
            // assigned to the preceding work. Preserve the periodic allocator
            // checkpoint, including logical epochs that reuse a fence.
            const auto preceding = source ? fence_.Submitted() : 0;
            bool reuse_fence = preceding && completion_epoch_ < 7 &&
                !device_work_dirty_ && !visibility_reports_.HasOpenSegment() && !gpu_timers_ &&
                !ext_ && !g_shader_hooks && !cap_ && !native_recording_ && !srv_history_ && !draw_history_.Enabled();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            reuse_fence = reuse_fence && !temp_recomp::ObservingConsumerInput();
#endif
            // Reclaim command/upload/descriptor storage at a bounded native
            // checkpoint even without a Present. Every reclaim still waits for
            // the actual fence; no callback is acknowledged early.
            if(reuse_fence){
                ++completion_epoch_;
            }else if(completion_epoch_>=7){
                if(rotate_completion_storage_)RotateCompletionStorage();else Submit(true);
            }else{
                Submit(false);
                if(FAILED(cl_.Restart(storage_frame_)))throw std::runtime_error("Native completion command-list reset failed");
                Begin();++completion_epoch_;
            }
            gpu_retirement_->Enqueue(fence_.Submitted(),marker);
        } catch (...) {marker.Complete(false);throw;}
    }
    void StopCompletionRetirement() override {
        // Normal app shutdown drains the render worker before process exit.
        // Save its observations here, even if the backend is kept alive.
        frame_observation_.reset();
        if (measure_frame_owners_ && !frame_owner_metrics_reported_) {
            frame_owner_metrics_reported_=true;
            LOGR("native completed frame owners: boundaries %llu references %llu maximum %zu",
                 (unsigned long long)ready_frame_owner_boundaries_,
                 (unsigned long long)ready_frame_owner_references_,most_frame_owner_references_);
            LOGR("native completed frame slice owners: early releases %llu",
                 static_cast<unsigned long long>(retired_frame_slice_references_));
            LOGR("native fullscreen commands: general %llu unscaled %llu linear %llu",
                 static_cast<unsigned long long>(fullscreen_draws_),
                 static_cast<unsigned long long>(unscaled_draws_),
                 static_cast<unsigned long long>(linear_present_draws_));
        }
        if(!gpu_retirement_||gpu_retirement_stopped_)return;
        gpu_retirement_stopped_=true;
        Flush();gpu_retirement_->Stop();const auto counts=gpu_retirement_->Stats();
        LOGR("native GPU completion retirement: accepted %llu completed %llu failed %llu pressure_waits %llu peak_pending %zu worker_stopped %u",(unsigned long long)counts.accepted,(unsigned long long)counts.completed,(unsigned long long)counts.failed,(unsigned long long)counts.pressure_waits,counts.peak_pending,unsigned(counts.stopped));
    }
    bool SupportsHostVertices() const override { return true; }
    void DrawHostVertices(const State& s, uint32_t prim, uint32_t count, const VertexBuffer& vertices) override;
    void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override;
    void Present(const Surface& front) override { PresentFrame(front, true); }
    void PresentProgress(const Surface& front) override { PresentFrame(front, false); }
    void PresentFrame(const Surface& front, bool paced);
    void Sync(uint32_t data, uint32_t size) override;
    void SyncAliasedColor(uint32_t data, uint32_t size) override { SyncColor(data, size, true); }
    void SyncLate(uint32_t data, uint32_t size) override;
    bool DeliverLate(uint32_t data, uint32_t size) override;
    void RecordLate(uint32_t data) override;
    void TrimDiscardedSnapshots();
    bool CanTrimLateReadbackStorage() const;
    void TrimColdLateReadbackStorage(uint64_t presented);
    void Flush() override;
    bool SupportsDeviceBusy() const override { return !ext_; }
    bool DeviceBusy() override;
    MemoryRegionBindings memory_regions_;
    bool SupportsMemoryRegions()const override{return !ext_;}
    void UpdateMemoryRegion(uint32_t,const MemoryRegion&)override;
    DeviceProgress ReadDeviceProgress() override;
    temp_recomp::D3D12VisibilityReports visibility_reports_;
    bool visibility_submission_pending_ = false;
    bool SupportsVisibilityReports()const override{return !ext_;}
    VisibilityReport CloseVisibilityReport(bool published_work_marker);
    void BeginVisibilityReport()override;
    VisibilityReport EndVisibilityReport()override;
    VisibilityReport EndVisibilityReportBeforeWorkMarker() override { return CloseVisibilityReport(true); }
    std::optional<VisibilityResult> ReadVisibilityReport(VisibilityReport)override;
    void WaitVisibilityReport(VisibilityReport)override;
    bool SupportsDeviceFences() const override { return !ext_; }
    DeviceFence InsertDeviceFence() override;
    bool DeviceFencePending(DeviceFence) override;
    bool SupportsDeviceFenceObservation()const override{return !ext_;}
    bool ObserveDeviceFence(DeviceFence)override;
    bool SupportsGpuWorkObservation()const override{return SupportsDeviceFenceObservation();}
    bool ObserveGpuWork(GpuWorkMarker marker)override{return ObserveDeviceFence({marker.value});}
    bool WaitForBoundGpuWork(uint64_t native_fence) override {
        if (!native_fence || !SupportsGpuWorkObservation() || !fence_ ||
            native_fence > fence_.Submitted() || !producer_completion_event_.Create()) return false;
        const auto hr = temp_recomp::WaitForGpuCompletion(
            fence_.Get(), producer_completion_event_.Get(), native_fence);
        if (FAILED(hr)) {
            LOGE("native GPU completion failed: %08lX", static_cast<unsigned long>(hr));
            throw std::runtime_error("native GPU completion failed; guest callbacks must not run");
        }
        return true;
    }
    void WaitDeviceFence(DeviceFence) override;
    void SetGamma(const uint8_t* ramp) override;
    void SetSourceGamma(const uint8_t* ramp) override;
    void SetGammaValues(const uint8_t* ramp,bool overlay_policy);

    ID3D12Device* Device() override { return dev_.Get(); }
    // Mark at GPU command emission as well as public entry: an upload drain
    // may submit/reset in the middle of a draw or copy.
    ID3D12GraphicsCommandList* List() override { device_work_dirty_=true;return OrderedList(); }
    void Release(ComPtr<ID3D12Resource> r) override { CurrentFrame().garbage.push_back(std::move(r)); }
    D3D12_CPU_DESCRIPTOR_HANDLE View(const Target& t) override { return target_views_.Color(t.view); }
    void Unbind() override { FlushStripBatch(); bound_rt_ = bound_ds_ = nullptr; }
    void Capture(Target& t, const char* tag, float mul) override;
    float Scale() const override { return scale_; }
    void GuestSize(uint32_t& w, uint32_t& h) const override {
        w = guest_w_;
        h = guest_h_;
    }
    uint64_t Presents() const override { return presents_; }

private:
    temp_recomp::D3D12Host& host_;
    const temp_recomp::D3D12HostBindings host_bindings_;
    const temp_recomp::D3D12GuestMemory guest_memory_;
    const VertexMemoryResolver vertex_memory_;
    bool pace_before_present_ = false;
    using OwnedGeometry = std::shared_ptr<const temp_recomp::GeometryRecord>;
    using StripBatch = temp_recomp::NativeIndexedStripBatch<temp_recomp::GeometryRecord>;

    struct StripBatchState {
        struct Variant {
            ID3D12PipelineState* original = nullptr;
            ComPtr<ID3D12PipelineState> restart;
        };
        StripBatch pending;
        std::array<Variant, 16> variants{};
        unsigned variant_count = 0;
        ID3D12PipelineState* original = nullptr;
        ID3D12PipelineState* extent_pipeline = nullptr;
        std::array<uint16_t, 16> extents{};
        PsoKey key{};
        ComPtr<ID3DBlob> vs, ps;
        std::array<uint8_t, sizeof(State::vsc)> vertex_bytes{};
        temp_recomp::DrawConstantUploadReuse<sizeof(State::vsc)> vertex_constants;
        uint64_t draws = 0, source_draws = 0;
        bool draining = false;
    };

    std::unique_ptr<StripBatchState> strip_batches_;
    bool QueueStrip(const OwnedGeometry&, const temp_recomp::ScissorCoverage&, const PsoKey&,
                    ID3D12PipelineState*, const DrawShaders&);
    ID3D12PipelineState* StripRestartPipeline(StripBatchState&);
    void FlushStripBatch();
    ID3D12GraphicsCommandList* OrderedList() { FlushStripBatch(); return cl_.Get(); }

    const bool gpu_retirement_requested_=temp_recomp::UseGpuCompletionRetirement(std::getenv("TEMP_RECOMP_GPU_COMPLETION_RETIREMENT"));
    std::unique_ptr<temp_recomp::D3D12CompletionRetirement> gpu_retirement_;
    uint32_t completion_epoch_=0;
    const bool rotate_completion_storage_=[]{
        const char*v=std::getenv("TEMP_RECOMP_ROTATE_COMPLETION_STORAGE");
        if(!v||!std::strcmp(v,"0"))return false;
        if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_ROTATE_COMPLETION_STORAGE must be0or1");
    }();
    bool gpu_retirement_stopped_=false;
    std::unique_ptr<temp_recomp::D3DShaderPrepareQueue> shader_prepare_;
    std::once_flag shader_prepare_once_;
    std::mutex shader_prepare_lifecycle_;
    std::atomic<bool> shader_prepare_stopped_{false};
    std::atomic<temp_recomp::D3DShaderPrepareQueue*> shader_prepare_ready_{nullptr};
    temp_recomp::D3DShaderPrepareQueue* StartShaderPreparation();
    void PrepareQueuedShape(const State&, const Assembled&, uint32_t, bool exact_draw) noexcept;
    temp_recomp::RecentShaderOffers exact_vertex_offers_;
    // Cache hits stay on the ordinary path until a real compile demonstrates
    // that speculative CPU work can help this renderer.
    std::atomic<bool> cold_vertex_shader_seen_{false};
    std::atomic<uint64_t> vertex_shader_generation_{0};
    // Producer-owned and bounded across this renderer's lifetime. A missed
    // hint always uses the ordinary compiler and in-memory shader cache.
    std::array<uint64_t,temp_recomp::D3DShaderPrepareQueue::kEntries> queued_vertex_keys_{};
    size_t queued_vertex_count_ = 0;
    // This filter can suppress a hint only. It never selects actual bytecode.
    std::array<std::atomic<uint64_t>,16> resolved_vertex_shaders_{};
    static uint64_t VertexShaderMask(uint64_t key) noexcept { return uint64_t{1} << (key & 63); }
    static size_t VertexShaderWord(uint64_t key) noexcept { return (key >> 6) & 15; }
    const std::unique_ptr<PixelSource> pixel_source_;
    PixelKey Pixel(const State&s,const TexInfo* textures){return pixel_source_?pixel_source_->Capture(s,textures):MakePixelKey(s,textures);}
    const std::unique_ptr<FixedVertexSource> fixed_vertex_source_;
    const FixedVertexControls& FixedVertex(const State& s) {return fixed_vertex_source_?fixed_vertex_source_->Capture(s):s.fixed_vertex;}
    const std::unique_ptr<FragmentSource> fragment_source_;
    const FragmentState& Fragment(const State& s) { return fragment_source_ ? fragment_source_->Capture(s) : s.fragment; }
    const std::unique_ptr<SamplerSource> sampler_source_;
    const std::unique_ptr<PipelineSource> pipeline_source_;
    std::unique_ptr<SurfaceMemorySource> surface_memory_source_;
    bool native_surface_memory_ = true;
    const bool uses_source_state_tables_ =
        sampler_source_ || pipeline_source_ || fragment_source_ || fixed_vertex_source_ || pixel_source_;
    std::unique_ptr<SurfaceCopySource> surface_copy_source_;
    std::unique_ptr<SurfaceUploadSource> surface_upload_source_;
    const PipelineState& Pipeline(const State& s) { return pipeline_source_ ? pipeline_source_->Capture(s) : s.pipeline; }
    SamplerArray source_samplers_{};
    bool recorded_state_ = false;

    using Frame = temp_recomp::D3D12FrameStorage<kSrvCount / kFrames>;
    using Alloc = temp_recomp::D3D12UploadSlice;
    temp_recomp::D3D12SharedUploadArena shared_upload_;
    temp_recomp::D3D12UploadSpare quiet_upload_spare_;
    std::atomic<bool> producer_pages_ready_{false};
    std::vector<std::shared_ptr<temp_recomp::QueuedGeometryRange>> pending_producer_ranges_;

    uint64_t KeepProducerRange(const temp_recomp::QueuedPageGeometry& geometry) {
        if (!geometry.BelongsTo(*this)) throw std::logic_error("Borrowed page belongs to another renderer");
        const auto& range = geometry.Range();
        if (!range->Pending())
            pending_producer_ranges_.push_back(range);
        const auto address = range->Resolve(geometry.Offset(),uint32_t(geometry.Storage().Bytes()));
        device_work_dirty_ = true;
        return address;
    }
    bool shared_first_upload_ = false;
    bool shared_serving_ = false;
    bool shared_draining_ = false;
    void DrainSharedUpload();

    void TryShareCompletedUploads(uint64_t completed);
    void ResetSharedUpload(const Frame& frame, uint64_t completed);
    HRESULT TryFramePrimary(Frame& frame, uint64_t capacity, uint64_t size, uint64_t align, Alloc& allocation);
    bool SharedUpload(const Frame& frame) const noexcept { return shared_serving_ && !frame.upload; }

    static constexpr auto kUploadReusePressure = temp_recomp::D3D12UploadPages::PreferredPageBytes * 3 / 2;
    static constexpr uint64_t kEarlyTextureLoanMinimum = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT / 2;

    Alloc Upload(uint64_t size, uint64_t align = 256, bool texture_copy = false);
    bool BorrowTextureUploadTail(const Frame& frame, uint64_t bytes, uint64_t completed, Alloc& allocation,
        uint64_t minimum = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
    Frame& CurrentFrame() { return frames_[storage_frame_]; }
    uint64_t PrimaryUploadCapacity(const Frame& frame) const noexcept {
        return texture_upload_tail_.Limit(frame.upload.Get(), frame.capacity);
    }
    uint32_t AllocSrvSlots(uint32_t n);
    std::shared_ptr<const temp_recomp::TargetSnapshot> ExportTargetPlanes(Target& target, size_t limit);
    temp_recomp::GuestDepthReadback ReadMappedFloat16Depth(Target& target);
    uint32_t AllocSamplerTable();
    void Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want) override;
    void Begin();
    void LogDebugLayerErrors() const;
    void Submit(bool wait, GpuWaitReason reason = GpuWaitReason::ExplicitFlush);
    void BeginGpuTiming();
    void CollectGpuTiming();
    void WaitFence(uint64_t value, GpuWaitReason reason);
    void ReclaimCompletedSubmission();
    bool ReuseCompletedStagingAtDraw();
    bool ResetCompletedUploads(uint64_t completed) noexcept;
    void RotateCompletionStorage();
    void SetFullViewport(uint32_t w, uint32_t h);
    void SetBlitTarget(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h);
    struct PreparedBlit {
        ID3D12PipelineState* pipeline;
        D3D12_GPU_VIRTUAL_ADDRESS constants;
        uint32_t views, samplers;
    };
    PreparedBlit PrepareBlit(const float uv[4], const BlitOptions&);
    void RecordBlit(ID3D12Resource*, DXGI_FORMAT, const PreparedBlit&);
    void Blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], bool gamma, bool alpha, uint32_t taps = 1,
              float mul = 1, DXGI_FORMAT rtv = kBgra) override {
        Blit(src, fmt, uvrect, BlitOptions{.gamma = gamma, .alpha = alpha, .taps = taps, .mul = mul, .rtv = rtv});
    }
    void Blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uvrect[4], const BlitOptions& o);
    uint32_t EnsureBlitSamplers();
    void DrawFullScreen(ID3D12PipelineState* pso, D3D12_GPU_VIRTUAL_ADDRESS cb, uint32_t srv_slot,
                        std::optional<uint32_t> sampler_slot = {});
    ID3D12Resource* Feedback(Target& t) override;
    void Resolve(Target& t) {
        if (t.range != 1 && ext_) ext_->Resolve(*this, t);
    }
    // Pass, then its step
    void Pass(const char* hlsl, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh, uint32_t w,
              uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3], const float p[8],
              float blend) override;
    ID3D12PipelineState* EnsurePassPipeline(const char* hlsl, const char* entry, DXGI_FORMAT rtv, float blend);
    Target* DepthBytesTarget(const ImageView& view);
    ID3D12Resource* DepthBytes(Target& t);
    ID3D12Resource* ShrunkSource(Target& t, int stage, DrawTextures& stages);
    // the draw being built blends with a signed equation: its colour target is the signed copy
    bool signed_draw_ = false;
    void EnterSignedBlend(Target& t, Target* depth);
    void ExitSignedBlend(Target& t);
    // targets whose console pixel average is current: a write to one takes it off
    std::vector<ID3D12Resource*> averaged_sources_;
    // Draw, in call order, each callee right after its caller
    bool DepthCopy(const State& s);
    ID3D12PipelineState* EnsureDepthCopyPipeline(const Target& src, const Target& dst);
    void DrawDepthCopy(Target& src, Target& dst, ID3D12PipelineState* pso);
    template<bool Timed>
    bool AssembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices,
                      Assembled& a, const VertexBuffer* host0);
    void DrawImpl(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices,
                  const VertexBuffer* host0,const OwnedGeometry& geometry={});
    template<bool Timed>
    void DrawImplTimed(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices,
                  const VertexBuffer* host0,const OwnedGeometry& geometry);
    // a draw the title made and this one does not: a capture line, and logged the first times
    void SkippedDraw(const State& s, uint32_t prim, uint32_t count, const char* why);
    bool BindTargets(const State& s, bool targets_validated = false);
    bool BindResolvedTargets(const State& s, Target* rt, Target* ds);
    void EnsureVertexShader(const State& s, const Assembled& a, DrawShaders& sh);
    template<bool Timed>
    bool BindStageTexturesAndTargets(const State& s, DrawTextures& stages, bool targets_validated);
    ID3D12Resource* BindTexture(const State& s, int stage, DrawTextures& stages);
    bool CreateImage(Tex&,const ImageView&,uint64_t,const uint32_t* =nullptr, bool try_packed=false);
    bool AllowsPackedPalette(const State&, int stage) const;
    void PromotePackedPalette(ComPtr<ID3D12Resource>&, DXGI_FORMAT&,
                              std::optional<temp_recomp::PaletteChannels>&, DrawTextures&, int stage);
    void PromoteImageResource(const D3D12ImageResource&, DrawTextures&, int stage);
    bool packed_palette_device_ = false;
    bool packed_palette_ready_ = false;
    bool CanDecodeImageOnGpu(const ImageView&,const uint32_t*);
    void UploadGpuDecodedImage(Tex&,const ImageView&,const uint32_t*,bool);
    temp_recomp::D3D12ImageDecoder image_decoder_;
    temp_recomp::D3D12ImageDecoder array_decoder_{temp_recomp::D3D12ImageDecodeTarget::ArraySlice};
    temp_recomp::D3D12TextureArrayCohorts texture_array_cohorts_;
    bool array_decoder_attempted_ = false;
    static constexpr unsigned kEncodedSlots = 8;
    static constexpr uint64_t kEncodedPageBytes = 1u << 20;
    static constexpr unsigned initial_decoded_slots_ = 2;
    struct EncodedPalettePool {
        explicit EncodedPalettePool(PackedPaletteMipLayout type) : layout(type), chain(std::in_place,type) {}
        const PackedPaletteMipLayout layout;
        std::optional<temp_recomp::D3D12PackedPaletteMipChain> chain;
        using Slots = temp_recomp::D3D12DecodedTextureSlots<EncodedPaletteImage, kEncodedSlots>;
        Slots slots;
        D3D12_RESOURCE_DESC decoded_shape{};
        bool growth_failed = false;
        std::shared_ptr<temp_recomp::D3D12EncodedTexturePage> page;
        bool ready = false;
        bool attempted = false;
    };
    EncodedPalettePool encoded_256_{PackedPaletteMipLayout::Square256};
    EncodedPalettePool encoded_128_{PackedPaletteMipLayout::Square128};
    std::array<std::weak_ptr<const EncodedPaletteColours>, 8> encoded_colours_;
    std::weak_ptr<temp_recomp::D3D12EncodedTexturePage> encoded_colour_append_;
    std::shared_ptr<const EncodedPaletteColours> StoreEncodedColours(
        std::shared_ptr<const PaletteVersion> colours);
    temp_recomp::D3D12PalettePreparation small_palette_preparation_;
    bool small_palette_preparing_ = false;
    uint64_t encoded_completion_ = 0;
    EncodedPalettePool& PalettePool(PackedPaletteMipLayout layout) noexcept {
        return layout == PackedPaletteMipLayout::Square128 ? encoded_128_ : encoded_256_;
    }
    std::shared_ptr<NativeArraySlice> ReserveArraySlice(const D3D12_RESOURCE_DESC&, const ImageView&,
                                                       const uint32_t* palette);
    bool AllowsArraySampling() const;
    void ExpandArraySlice(ComPtr<ID3D12Resource>&, std::shared_ptr<NativeArraySlice>&);
    void ExpandArrayImage(D3D12ImageResource const&);
    void RetainImageSlice(D3D12ImageResource const&);
    bool PrepareArrayDecoder();
    EncodedPalettePool::Slots::SlotPair GrowDecodedSlots(EncodedPalettePool&);
    bool PrepareEncodedSlots(EncodedPalettePool&, const D3D12_RESOURCE_DESC&, uint64_t page_capacity);
    bool PrepareSmallPalette(EncodedPalettePool&, const D3D12_RESOURCE_DESC&, uint64_t page_capacity);
    std::shared_ptr<const EncodedPaletteImage> StoreEncodedPalette(
        const D3D12_RESOURCE_DESC&, const ImageView&, const uint32_t*);
    void DecodeStoredPalette(const EncodedPaletteImage&, ID3D12Resource&, NativeArraySlice*, uint32_t);
    void FinishImageCompute();
    ID3D12Resource* MaterializeEncodedPalette(const EncodedPaletteImage&);
    ID3D12Resource* BindEncodedPalette(const std::shared_ptr<const EncodedPaletteImage>&,
        const ImageView&, int, DrawTextures&, bool, temp_recomp::D3D12SrvSource*);
    temp_recomp::D3D12DepthPack depth_pack_;
    bool image_decode_enabled_=true; // cleared when the device cannot run the GPU decoder
    temp_recomp::TextureDecodeAllocationCache image_decode_allocation_;
    ComPtr<ID3D12Device4> decode_allocation_device_;
    temp_recomp::D3D12TextureAllocationSizes texture_allocation_sizes_;
    uint64_t gpu_decoded_levels_=0,gpu_encoded_upload_bytes_=0;
    bool ReadImageResource(const D3D12ImageResource&,uint32_t,uint32_t,std::vector<uint8_t>&,temp_recomp::ImageRows&);
    ID3D12Resource* BindImageResource(int, const ImageView&, const std::shared_ptr<const ImageResource>&,
                                     DrawTextures&, const PaletteView* = nullptr, const State* = nullptr);
    uint64_t image_resource_retention_epoch_=1;
    temp_recomp::D3D12BgraScratch bgra_scratch_;
    temp_recomp::CommandPaletteUploads command_palettes_;
    temp_recomp::D3D12SrvAttachments image_resource_srvs_{this};

    void UploadImage(Tex&,const ImageView&,const uint32_t*,bool);
    bool UploadImageWithLayout(Tex&,const ImageView&,const uint32_t*,bool);
    bool unrestricted_texture_copies_ = false;
    bool group_texture_upload_writes_ = false;
    ID3D12Resource* BindImage(const State&,int,const ImageView&,DrawTextures&);
    ID3D12Resource* BindImageTarget(const State&,int,const ImageView&,Target&,DrawTextures&);
    void UploadImageTarget(Target&,const ImageView&,SurfaceWriteRevision);
    ID3D12Resource* BindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, bool box,
                                      DrawTextures& stages);
    ID3D12Resource* BindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi,
                                     DrawTextures& stages);
    HRESULT CreateTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi);
    void UploadTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint8_t* p, const uint32_t* colours,
                       bool same);
    void UploadTextureLevel(Tex& tx, uint32_t f, uint32_t l, const temp_recomp::ImageRows& pixels,
                            temp_recomp::D3D12TextureTransfer transfer = {});
    void EnsurePixelShader(const PixelKey& pk, DrawShaders& sh, const PixelCombinerProgram* native, const FixedPixelProgram* fixed);
    void BuildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, PsoKey& k);
    ID3D12PipelineState* EnsurePipeline(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps);
    void UploadConstants(const State& s, const DrawShaders& sh, const PsoKey& k, const DrawTextures& stages,
                         GuestExtent size, DrawConstants& c, bool reuse_vertex_upload);
    void FillTextureConstants(const State& s, const FragmentState& fragment, const DrawTextures& stages,
                              DrawConstants& c, uint32_t observable_bytes = sizeof(DrawConstants));
    void FillTexelConstants(int i, uint32_t width,uint32_t height, const DrawTextures& stages, DrawConstants& c);
    void CaptureDraw(const State& s, uint32_t prim, uint32_t count, const PsoKey& k, const DrawConstants& c,
                     const DrawTextures& stages);
    void CaptureTextures(const State& s, const DrawTextures& stages);
    void EndDrawCapture(const State& s, const Assembled& a, uint32_t count, const DrawConstants& c);
    void CaptureInputs(const State& s, const Assembled& a, const DrawConstants& c);
    void CaptureShaders(const State& s, const Assembled& a, const DrawShaders& sh, const PixelKey& pk);
    void CaptureShader(const char* kind, uint64_t key, const std::string& src);
    template<bool Timed>
    void SetTextureViewsAndSamplers(const State& s, const Assembled& a, DrawTextures& stages,std::optional<bool>unit_hint={});
    uint32_t EnsureStageSamplers(const State& s, const DrawTextures& stages, bool clamp);
    // returns the scissor it set
    void SetViewportScissor(const State& s, GuestExtent size,temp_recomp::ScissorCoverage& out);
    void SetBlendFactorStencilRef(const State& s);
    void DrawGeometry(const Assembled& a, const temp_recomp::ScissorCoverage* clip = nullptr,
                      const D3D12GeometryResource* resident = nullptr, bool use_pipeline_layout = false,
                      const temp_recomp::QueuedPageGeometry* borrowed = nullptr);
    Alloc UploadIndexedVertexBuffer(const Assembled& a);
    bool UploadVertexBuffers(const Assembled& a, bool use_pipeline_layout);
    bool BindNativeVertexFetch(const Assembled&,const D3D12GeometryResource*);
    static constexpr size_t GeometryArenaBytes=4u<<20,GeometryArenaCount=4,GeometryCacheCount=4096;
    std::vector<std::shared_ptr<D3D12GeometryArena>>geometry_arenas_;
    // One reusable 4MiB arena. Other pages live only while queued/GPU versions
    // own them, just like ordinary frame uploads; no whole-game resident cache.
    uint64_t unused_texture_table_draws_=0,unused_image_bindings_=0;
    uint64_t skipped_unit_coordinate_scans_=0;
    std::mutex producer_geometry_mutex_;
    temp_recomp::D3D12ProducerGeometryPool producer_geometry_pool_;
    std::atomic<DWORD>geometry_renderer_thread_{GetCurrentThreadId()};
    std::vector<std::shared_ptr<const D3D12GeometryResource>>geometry_cache_;size_t geometry_cache_cursor_=0;
    std::shared_ptr<const int>geometry_resource_lifetime_=std::make_shared<const int>(0);uint64_t geometry_resource_clock_=0,geometry_resource_uploads_=0,geometry_resource_upload_bytes_=0,geometry_resource_binds_=0,geometry_resource_readbacks_=0;
    std::shared_ptr<const D3D12GeometryResource>CreateGeometryResource(const temp_recomp::GeometryRecord&);
    std::shared_ptr<const temp_recomp::GeometryRecord>ReadGeometryResource(const D3D12GeometryResource&,size_t);
    void RetainGeometryResource(const std::shared_ptr<const D3D12GeometryResource>&);
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
    bool ordered_geometry_hardware_=false;
    // The worker publishes an arena only after warming it through a normal
    // geometry allocation. Producers never traverse the worker's live vector.
    std::array<std::atomic<std::weak_ptr<D3D12GeometryArena>>,GeometryArenaCount> ordered_geometry_arenas_;
    void PrepareOrderedGeometry(const std::shared_ptr<const D3D12GeometryResource>&);
#if TEMP_RECOMP_NATIVE_INDEXED_PACKER
    temp_recomp::D3D12IndexedPackerLibrary<temp_recomp::IndexedPackerBindingRecipe,
        temp_recomp::generated_indexed_tails::Tail,
        temp_recomp::generated_indexed_packers::Recipes.size()> indexed_packers_;
#endif
#endif

    // shaders by source hash: Compile returns the bytecode and sets hash
    ID3DBlob* Compile(const std::string& src, const char* entry, const char* profile, uint64_t& hash);
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    std::filesystem::path dxc_path_;
    TempDxilCacheIdentity dxc_identity_{};
    bool dxc_identity_valid_ = false;
    std::unique_ptr<temp_recomp::DxcShaderCompiler> dxc_session_;
    bool ConfigureDxil();
    ID3DBlob* CompileDxil(const std::string& source, const char* entry,
                         const char* profile, uint64_t& hash);
#endif
    temp_recomp::XboxPixelArithmetic PixelArithmetic() const noexcept {
#if TEMP_RECOMP_BUILD_DXC_SHADERS
        if (!dxc_path_.empty()) return temp_recomp::XboxPixelArithmetic::ExplicitMultiplyAdd;
#endif
        return temp_recomp::XboxPixelArithmetic::Legacy;
    }
    // Blit's pipeline
    ID3D12PipelineState* EnsureFullscreenPipeline(temp_recomp::D3D12FullscreenPass pass, DXGI_FORMAT format);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC FullScreenPipelineDesc(ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT rtv) const;
    // Init, in order, each callee right after its caller
    bool CreateDevice();
    bool CreateSwapChain(HWND hwnd);
    bool CreateHeaps();
    HRESULT CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE t, uint32_t n, bool visible, ComPtr<ID3D12DescriptorHeap>& out);
    bool CreateBackBufferViews();
    bool CreateRootSignature();
    bool CreateFrames();
    void LoadSettings();
    // Present, in call order, each callee right after its caller; DrawFrame runs Compose, which runs the two after it,
    // and DrawHdr
    void FinishCapture(const Surface& front);
    void StartCapture();
    void ResizeSwap();
    // ResizeSwap's HDR output steps. Init reports the initial output with HDR off.
    void ReportOutput(temp_recomp::D3D12HdrMode want, bool known, const char* why, HRESULT hr);
    void MappingText(char* out, size_t n) const;
    void PrepareGammaRamp();
    void DrawFrame(Target* t, uint32_t bi);
    void Compose(Target* t, D3D12_CPU_DESCRIPTOR_HANDLE rh);
    D3D12_VIEWPORT FrameViewport() const;
    void BlitFrame(Target& t, const D3D12_VIEWPORT& viewport);
    bool DrawUnscaledFrame(Target& t, const D3D12_VIEWPORT& viewport, D3D12_CPU_DESCRIPTOR_HANDLE output);
    bool DrawLinearFrame(Target& target, D3D12_CPU_DESCRIPTOR_HANDLE output);
    void RenderUi();
    bool PrepareCaptureNotice();
    void HoldPaused(Target* t);
    void DrawHdr(D3D12_CPU_DESCRIPTOR_HANDLE rh);
    void ReleaseOldTextures();
    void LogResourceFootprint() const noexcept;
    void SweepReclaimedTextureCohorts(uint64_t presented);
    void RetireReclaimedTargetMirrors();
    void ResetFrame();
    void GrowCompletedUploadFrame(Frame& frame);
    bool CanReuseUploadOwner() const noexcept;
    void CreateMissingUploadOwner(Frame& frame, uint64_t first_upload = 0);
    void ReuseUploadOwner(Frame& frame, uint64_t completed);
    void CountFps();
    void ApplySettings();
    bool RescaleTargets(float scale, float widen);
    ComPtr<ID3D12Resource> Shrink(ID3D12Resource* src, D3D12_RESOURCE_STATES& st, DXGI_FORMAT fmt, uint32_t w,
                                  uint32_t h, const ShrinkOptions& o = {});
    using ReadbackMapping = temp_recomp::D3D12ReadbackMapping;
    HRESULT ReadBack(ID3D12Resource* res, ReadbackMapping& out, bool borrow_spare = false);
    void CapStep(const Surface& rt);
    // a resource CapSave shrinks to w x h and writes, in state *state, colour times mul
    struct CapImage {
        ID3D12Resource* res;
        D3D12_RESOURCE_STATES* state;
        DXGI_FORMAT fmt;
        uint32_t w;
        uint32_t h;
        float mul = 1;
    };
    void CapSave(const CapImage& img, const char* name);
    void CapSave(Target& t, const char* name);
    // XBE_CAPTURE_PROBE: the probed pixel after a capture's clear or draw into a frame sized target (true when it took a
    // slot), whether the draw's triangles reach that pixel, then the story of both at the capture's end
    bool ProbeTarget(Target& t, bool clear);
    void ProbeCover(const PsoKey& k, const DrawShaders& sh, const Assembled& a, ID3D12PipelineState* pso,
                    const temp_recomp::ScissorCoverage& scissor);
    void FinishProbe(const Target* front);
    // a surface's place in targets_: its key, console size and entry, end when it has none
    struct TargetSlot {
        uint32_t data;
        uint64_t key;
        uint32_t gw;
        uint32_t gh;
        std::unordered_map<uint64_t, Target>::iterator it;
        bool sized;  // the entry is there at the surface's size
    };
    void CaptureTargetBacking(Target&,const Surface&);
    Target* FindTarget(const Surface& s, bool depth);
    Target* EnsureTarget(const Surface& s, bool depth, bool validated = false);
    Target* EnsureDepthTarget(const State& s, bool validated = false);
    // EnsureTarget's steps, in call order
    TargetSlot FindTargetSlot(const Surface& s, bool depth, uint64_t alt);
    uint64_t SizedTargetKey(uint32_t data, bool depth, uint32_t gw, uint32_t gh) const;
    bool TargetStale(uint32_t data) const;
    using TargetIterator = std::unordered_map<uint64_t, Target>::iterator;
    std::pair<TargetIterator, bool> InsertTarget(uint64_t key, Target&& target);
    void EraseTarget(TargetIterator target);
    void ReleaseTarget(TargetIterator target);
    // the main frame is drawn wider than the console's so an ultrawide display shows more world at the sides
    uint32_t WidenedGuestWidth() const;
    bool IsFrameTarget(const Target& t) const;
    GuestExtent BoundExtent(const Surface& s) const;
    bool DescribeGuestTexture(uint32_t header, TextureDesc& description) const;
    void ReadSurfaceExtent(const Surface& surface, uint32_t& width, uint32_t& height) const;
    uint32_t ReadSurfaceIdentity(const Surface& surface) const;
    void TraceNativeView(uint64_t frame, const State&, const Assembled&, uint64_t shader_key,
                         uint32_t width, uint32_t height);
    bool CopyGuestSurface(const Surface& src, const Surface& dst, uint32_t count,
                          uint32_t rects, uint32_t points);
    bool hardware_target_heap_ = false;
    bool CreateTargetResource(Target& t, const Surface& s);
    bool AllocateTarget(Target& t);
    bool CreateTargetView(Target& t, bool clear = true);
    void SetTargetDimensions(Target& t, float scale) const;
    ID3D12PipelineState* RetainedProjectionPipeline(DXGI_FORMAT format, bool depth_target, uint8_t stencil_bit);
    void ReprojectRetainedTarget(RetainedGpuTarget& source, Target& destination,
                                 const RetainedTargetBinding& binding, bool complete = true);
    bool SupportsRetainedRenderTargets() const override { return SupportsHostSurfaceTargets(); }
    void DiscardRenderTargetBacking(uint32_t first, uint32_t bytes) override;
    std::vector<RetainedRenderTargetPtr> TakeRetainedRenderTargets(std::span<const RetainedTargetBinding>) override;
    bool RestoreRetainedRenderTarget(const RetainedTargetBinding&, RetainedRenderTargetPtr&) override;

    // UploadTarget, then its step
    void UploadTarget(Target&, const Surface&, std::optional<SurfaceWriteRevision> = std::nullopt);
    void UploadCpuTargetWrites(Target&, const Surface&);
    template<class FillRows>
    void UploadColorTarget(Target&, uint32_t width, uint32_t height, const float uv[4],
                           bool overlay, SurfaceWriteRevision, FillRows&&);
    void UploadColorRows(Target&, uint32_t width, uint32_t height, const float uv[4],
                         SurfaceWriteRevision, std::span<const uint8_t>, uint32_t pitch);
    bool UseNativeBgraUpload() const;
    template<class FillRows>
    bool TryDirectBgraSurface(Target&, uint32_t width, uint32_t height, const float uv[4], bool overlay, FillRows&&);
    bool TryNativeSurfaceUpload(Target&,const Surface&,SurfaceWriteRevision);
    template<class FillRows>
    ComPtr<ID3D12Resource> CreatePixelTexture(uint32_t w, uint32_t h, FillRows&& fill_rows);
    ComPtr<ID3D12Resource> CreatePixelTexture(std::span<const uint8_t> px, uint32_t pitch, uint32_t w, uint32_t h);
    // Clear's arguments past the state
    struct ClearArgs {
        uint32_t count;
        const uint8_t* rects;
        uint32_t flags;
        uint32_t color;
        float z;
        uint32_t stencil;
    };
    void ClearTarget(Target& t, const State& s, const ClearArgs& c, temp_recomp::D3D12TargetClearRects& scratch);
    // Copy's guest lists: count src_rects, dst_points 0 or one per rect
    struct CopyList {
        uint32_t count;
        uint32_t src_rects;
        uint32_t dst_points;
    };
    void CopyByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t,
                    const CopyList& l);
    void CopyByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state, Target& dst_t,
                      const CopyList& l);
    void CopyHostByDraw(const Target&,ID3D12Resource*,D3D12_RESOURCE_STATES&,Target&,CopyRegions);
    void CopyHostByRegion(const Target&,ID3D12Resource*,D3D12_RESOURCE_STATES&,Target&,CopyRegions);
    // the target as a guest sized BGRA copy source, and the shrunk copy that holds it when it is not one already
    struct CopySource {
        ID3D12Resource* res;
        ComPtr<ID3D12Resource> down;
    };
    CopySource PrepareCopySource(Target& t, const ShrinkOptions& o);
    CopySource PrepareAliasedColorCopy(Target& t);
    ShrinkOptions FindLateProjection(const Target& target) const noexcept;
    ComPtr<ID3D12Resource> TryShareLateProjection(const Target& target);
    void SyncColor(uint32_t data, uint32_t size, bool exact);
    // RecordLate's steps, under late_lock_
    struct Late;
    void ResetLate(Late& l, const Target& t);
    ID3D12Resource* PrepareLateSource(Target& t, Late& l);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    void RecordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src,uint32_t);
#else
    void RecordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src);
#endif

    ComPtr<IDXGIFactory4> factory_;
    ComPtr<ID3D12Device> dev_;
    ComPtr<ID3D12CommandQueue> queue_;
    temp_recomp::D3D12Display display_;
    temp_recomp::D3D12QueueFence fence_;
    temp_recomp::D3D12FenceEvent producer_completion_event_;
    bool device_work_dirty_=false;
    // Allocated only for explicit profiling after a Tracy connection is present.
    std::unique_ptr<temp_recomp::D3D12BatchTimers> gpu_timers_;
    bool gpu_timing_attempted_ = false, gpu_timing_failed_ = false;
    uint32_t gpu_queue_timing_samples_ = 0;
    Frame frames_[kFrames];
    temp_recomp::D3D12TextureUploadTail texture_upload_tail_;
    uint64_t upload_reuse_fence_ = 0;
    const bool measure_frame_owners_=std::getenv("TEMP_RECOMP_FRAME_OWNER_METRICS")!=nullptr;
    uint64_t ready_frame_owner_boundaries_=0, ready_frame_owner_references_=0;
    uint64_t retired_frame_slice_references_ = 0;
    uint64_t fullscreen_draws_ = 0, unscaled_draws_ = 0, linear_present_draws_ = 0;
    size_t most_frame_owner_references_=0;
    bool frame_owner_metrics_reported_=false;
    temp_recomp::UploadArenaBudget upload_budget_;
    uint64_t upload_page_hits_=0,upload_page_fallbacks_=0;
    bool demand_uploads_=false;
    uint32_t upload_growth_failures_ = 0;
    // Actual GPU completion governs sharing;0/unknown retain independent owners.
    const bool reuse_completed_uploads_=[] {const char*p=std::getenv("TEMP_RECOMP_COMPLETED_UPLOAD_REUSE");return !p||std::strcmp(p,"1")==0;}();
    uint64_t upload_owner_handoffs_=0,upload_owner_retired_bytes_=0,upload_owner_recreations_=0;
    uint64_t frame_ = 0;
    uint32_t storage_frame_ = 0; // Existing fenced storage slots,independent of presents.
    // Declared before resource maps: every borrowed CPU source lease dies first.
    std::unique_ptr<temp_recomp::D3D12SrvSourcePool> srv_sources_;
    temp_recomp::D3D12SrvSource null_srv_source_;
    bool use_srv_sources_ = false;
    temp_recomp::D3D12SrvTable srv_table_;
    temp_recomp::D3D12ExactSrvTable exact_srv_table_{[] {
        const auto* value = std::getenv("TEMP_RECOMP_SRV_SOURCE_TABLE_HISTORY");
        return value && std::strcmp(value, "1") == 0;
    }()};
    void InvalidateSrvTables() {
        srv_table_.Invalidate();
        exact_srv_table_.Invalidate();
        if (srv_history_) srv_history_->Invalidate();
    }
    std::unique_ptr<temp_recomp::D3D12SrvHistory> srv_history_;
    temp_recomp::D3D12CommandRecording<kFrames> cl_;
    const bool attach_host_ui_;
    // capture runs: PAUSED and "Frame saved" drawn over the picture (the title is hidden in fullscreen and a beep
    // is not heard by everyone)
    const bool capture_notices_ = attach_host_ui_ && !diag::CaptureDir().empty();
    bool pause_shown_ = false;  // this present's picture says PAUSED
    uint32_t notice_stamp_ = 0;  // the capture last written, shown until notice_until_
    std::chrono::steady_clock::time_point notice_until_{};
    std::optional<std::chrono::steady_clock::time_point> start_notice_from_;  // the first frame shown
    std::chrono::steady_clock::time_point start_notice_until_{};
    float start_notice_opacity_ = 0;
    temp_recomp::D3D12UiRenderer ui_renderer_;
    temp_recomp::D3D12DrawBindings draw_bindings_;
    ComPtr<ID3D12DescriptorHeap> srv_heap_;
    temp_recomp::D3D12DescriptorAddresses srv_addresses_;
    ComPtr<ID3D12DescriptorHeap> srv_primary_heap_;
    bool adaptive_srv_frames_=false;
    temp_recomp::D3D12SamplerPages sampler_pages_;
    temp_recomp::D3D12TargetDescriptors<kRtvCount, kDsvCount, kFrames> target_views_;
    ComPtr<ID3D12DescriptorHeap> ui_heap_;
    ComPtr<ID3D12DescriptorHeap> depth_bytes_view_;  // one colour view, written again for each pass
    uint32_t srv_inc_ = 0;
    ComPtr<ID3D12RootSignature> root_;
    temp_recomp::NativeShaderBytecode<CompiledShader> shader_bytecode_;
    bool full_vertex_constant_reference_=false; // render-thread-only replay selection
    temp_recomp::DrawConstantUploadReuse<sizeof(DrawConstants)> draw_constant_upload_;
    temp_recomp::QueuedConstantUpload queued_vertex_upload_;
    std::shared_ptr<const VertexProgram> bounded_vertex_program_;
    std::optional<BoundedVertexConstants> bounded_vertex_constants_;
    uint64_t unused_vertex_constant_draws_=0,unused_vertex_constant_bytes_=0;
    temp_recomp::D3D12TextureResidency texture_residency_;
    temp_recomp::D3D12SmallTexturePool small_texture_pool_{texture_residency_};
    bool TrySmallSampledTexture(const D3D12_RESOURCE_DESC& desc,ComPtr<ID3D12Resource>& resource) {
        if(ext_||cap_||native_recording_||draw_history_.Enabled())return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(temp_recomp::ObservingConsumerInput())return false;
#endif
        return small_texture_pool_.TryCreate(dev_.Get(),List(),desc,D3D12_RESOURCE_STATE_COPY_DEST,resource,&texture_allocation_sizes_)==S_OK;
    }
    NativePixelShaderSelection native_pixel_selection_;
    temp_recomp::D3D12GraphicsPipelines<PsoKey> psos_;
    temp_recomp::VertexStreamPrefixReuse last_stream_prefixes_;
    using StageSamplerDescriptors = std::array<D3D12_SAMPLER_DESC, 4>;
    using StageSamplerKey = temp_recomp::PipelineCacheKey<StageSamplerDescriptors>;
    std::unordered_map<StageSamplerKey, uint32_t, StageSamplerKey::Hash, StageSamplerKey::Equal> samplers_;
    std::optional<uint32_t> blit_sampler_slot_;
    SamplerTableSelection sampler_table_{[] {
        const auto* value = std::getenv("TEMP_RECOMP_SAMPLER_TABLE_HISTORY");
        if (!value || !std::strcmp(value, "0")) return false;
        if (!std::strcmp(value, "1")) return true;
        throw std::invalid_argument("TEMP_RECOMP_SAMPLER_TABLE_HISTORY must be 0 or 1");
    }()};
    // Experimental: full-game timing must justify enabling this selection cache.
    bool reuse_sampler_tables_ = false;
    std::unique_ptr<temp_recomp::InlineConstantControl> sampler_comparison_;
    std::unordered_map<uint64_t, Target> targets_;
    temp_recomp::TargetReclamationSweep target_reclamation_;
    temp_recomp::TargetFrameUsage target_usage_;
    std::unordered_map<uint64_t, Tex> textures_;  // by data address, with a P8 texture's palette address or the signed channels above
    temp_recomp::D3D12ReclaimedTextureReuse reclaimed_textures_;
    temp_recomp::DirectImageSignatureReuse direct_image_signatures_;
    temp_recomp::D3D12FullscreenPipelines fullscreen_pipelines_;
    std::unordered_map<uint64_t, ComPtr<ID3D12PipelineState>> blit_psos_;
    Extension* ext_ = nullptr;
    // one frame capture: every draw in a text file, each target as the frame leaves it, the textures it read
    FILE* cap_ = nullptr;
    NativeCaptureValues cap_values_;
    NativeDrawHistory draw_history_;
    std::filesystem::path cap_dir_;
    uint32_t cap_i_ = 0;
    uint32_t cap_rt_ = 0;
    std::unordered_set<uint32_t> cap_seen_;
    std::unordered_set<uint64_t> cap_sh_;
    struct CapTex {
        ComPtr<ID3D12Resource> res;
        DXGI_FORMAT fmt;
        uint32_t data;
        uint32_t w;
        uint32_t h;
        std::string guest;  // GuestTextureBytes at its first bind
        bool zero;          // every byte of it zero in guest memory then
        bool cube = false;
    };
    ComPtr<ID3D12Resource> CapFace(const CapTex& cube, uint32_t face);
    std::vector<CapTex> cap_tex_;
    // XBE_CAPTURE_PROBE: one readback slot per probed clear or draw, in the order they were recorded
    struct Probe {
        uint32_t index;  // its number in frame.txt
        uint32_t rt;     // the target's data address
        bool clear;
    };
    ComPtr<ID3D12Resource> probe_rb_;  // the pixels, a slot each, then the coverage results, 8 bytes each
    ComPtr<ID3D12QueryHeap> probe_q_;  // a binary occlusion query per slot
    std::vector<Probe> probes_;
    uint32_t probe_x_ = 0;  // the pixel last probed, in its target's pixels
    uint32_t probe_y_ = 0;
    // this capture's probe point on the picture: XBE_CAPTURE_PROBE, else where the mouse pointed at Insert
    bool probe_on_ = false, probe_pointer_ = false;
    uint32_t cap_stamp_ = 0;  // the capture folder's name, HHMMSS as a number
    float probe_fx_ = 0, probe_fy_ = 0;
    bool ProbePoint(float& fx, float& fy) const {
        fx = probe_fx_;
        fy = probe_fy_;
        return probe_on_;
    }
    temp_recomp::D3D12GammaRamp gamma_ramp_;
    temp_recomp::D3D12FeedbackRegion feedback_region_;
    std::shared_ptr<const VertexProgram> feedback_vertex_program_;
    std::optional<FeedbackVertexProjection> feedback_vertex_projection_;
    void RecordFeedbackDraw(const State&, const DrawShaders&, const Assembled&, GuestExtent,
                            const temp_recomp::ScissorCoverage&, bool immutable_cpu_shape);
    void TransitionResource(ID3D12Resource*, D3D12_RESOURCE_STATES&, D3D12_RESOURCE_STATES);
    Target* bound_rt_ = nullptr;
    Target* bound_ds_ = nullptr;
    Target* draw_rt_ = nullptr;  // the draw's targets, the bound ones go when a texture's copy is drawn
    Target* draw_ds_ = nullptr;
    uint32_t guest_w_ = 640;
    uint32_t guest_h_ = 480;
    float scale_ = 1.0f;
    float widen_ = 1.0f;  // the frame target's width over the console's, latched with scale_
    // surfaces locked without a wait: copies in flight, the newest finished one goes to guest memory
    struct Late {
        uint64_t snapshot_release_at = 0;
        uint64_t readback_release_at = 0;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        uint32_t input_generation=0;
#endif
        ComPtr<ID3D12Resource> rb[kFrames];
        ComPtr<ID3D12Resource> down;
        D3D12_RESOURCE_STATES down_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
        uint64_t fence[kFrames] = {};
        uint64_t frame[kFrames] = {};
        uint64_t delivered = 0;
        SurfaceCpuBacking captured_memory;
        std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime> mirror_lifetime;
        uint32_t gw = 0;
        uint32_t gh = 0;
        uint32_t row_pitch = 0;
        uint32_t next = 0;
    };
    std::unordered_map<uint32_t, Late> late_;
    temp_recomp::SurfaceSnapshotStorage surface_snapshots_;
    uint64_t next_snapshot_trim_ = 0;
    uint64_t next_readback_trim_ = 0;
    ComPtr<ID3D12Resource> spare_late_readback_;
    std::mutex late_lock_;                      // DeliverLate runs on the title's thread
    std::atomic<uint64_t> presents_seen_{0};    // presents_ for DeliverLate
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    std::shared_ptr<temp_recomp::ConsumerInputClock>input_clock_;uint32_t last_late_session_=0,last_late_sequence_=0;
    void SetConsumerInputClock(std::shared_ptr<temp_recomp::ConsumerInputClock>clock)override{input_clock_=std::move(clock);}
    std::unique_ptr<temp_recomp::LateReadbackInputTrace>late_input_;bool late_input_checked_=false;uint32_t late_input_generation_=0;
    void ObserveLateInput(uint32_t,uint32_t,uint32_t,uint32_t,const Late*,temp_recomp::SurfaceMemoryView,uint64_t,uint64_t,int,uint64_t,uint64_t,std::span<const uint8_t> = {},uint32_t = 0)noexcept;
#endif
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    struct InputReadback{ComPtr<ID3D12Resource>source,buffer;temp_recomp::ConsumerInputTrace*sink=nullptr;uint32_t request=0;uint64_t bytes=0;};
    std::vector<InputReadback>input_readbacks_;uint64_t input_readback_bytes_=0;
    uint64_t input_readback_peak_=0,input_snapshot_waits_=0,input_snapshot_maps_=0;
    void SnapshotInputResource(ID3D12Resource*,D3D12_RESOURCE_STATES,uint32_t,bool=false)noexcept;
    void SnapshotInputDestination(Target&)noexcept;
    void DrainInputSnapshots(uint64_t)noexcept;
#endif
    std::unique_ptr<temp_recomp::NativeRecording>native_recording_;
    std::unique_ptr<NativeRecordingControl>native_record_control_;
    void BeginNativeRecording(size_t limit=temp_recomp::RenderRecord::DefaultLimit);
    std::unique_ptr<temp_recomp::NativeRecording>EndNativeRecording(const Surface&front={});
    NativeRecordingCheck VerifyNativeRecording(temp_recomp::NativeRecording&,std::ostream*benchmark=nullptr);
    void BenchmarkNativeRecording(temp_recomp::NativeRecording&,uint32_t,const std::vector<std::shared_ptr<const temp_recomp::TargetSnapshot>>&,std::ostream&);
    void NativeRecordedUpload(Target&);
    void ConfigureNativeRecording();void PollNativeRecording();void FinishNativeRecording(const Surface&);
    Assembled asm_;  // kept between draws for its buffers
    bool tearing_ = false;
    bool unscaled_present_supported_ = false;
    temp_recomp::D3D12HdrToneMapping hdr_mapping_;
    temp_recomp::D3D12HdrComposite hdr_composite_;
    uint32_t map_white_ = 0;  // PaperWhiteNits and PeakNits as last logged
    uint32_t map_peak_ = 0;
    std::string output_log_;  // ReportOutput's lines as last logged
    std::unique_ptr<temp_recomp::D3D12FrameObservation> frame_observation_;
    const uint64_t resource_footprint_frame_ = [] {
        const auto* value = std::getenv("TEMP_RECOMP_RESOURCE_FOOTPRINT_FRAME");
        if (!value) return uint64_t{0};
        uint64_t frame = 0;
        const auto end = value + std::strlen(value);
        const auto parsed = std::from_chars(value, end, frame);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !frame) {
            LOGW("Resource footprint requires a positive presentation number");
            return uint64_t{0};
        }
        return frame;
    }();
    const std::array<uint64_t, 2> host_heap_frames_ = [] {
        const auto frames = temp_recomp::HostHeapObservationFrames();
        if (!frames[0] && std::getenv("TEMP_RECOMP_HOST_HEAP_FRAMES"))
            LOGW("Host heap observation requires two increasing presentation numbers");
        return frames;
    }();
    uint64_t presents_ = 0;
    double fps_ = 0;
    std::chrono::steady_clock::time_point fps_t_ = std::chrono::steady_clock::now();
    uint64_t fps_n_ = 0;
};

void D3D12Backend::CaptureTargetBacking(Target&t,const Surface&s){
    if(!SurfaceMirrorBound(s.storage))return;
    const auto next=CaptureSurfaceCpuBacking(s.storage,t.gw,t.gh,t.depth);
    if(t.captured_memory.data==next.data&&t.captured_memory.bytes==next.bytes&&t.captured_memory.pitch==next.pitch)return;
    std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime> lifetime;
    if (t.native_memory && !t.depth) {
        if (const auto observe = temp_recomp::physical_allocation_observer.load(std::memory_order_acquire))
            lifetime = observe(t.data, next.data, next.bytes);
    }
    const bool packed = IsPackedColorBacking(next);
    if (packed) {
        const auto physical = guest_memory_.PhysicalAddress(t.data);
        if (physical.allocation_id && guest_memory_.Matches(t.data, next.data)) {
            const auto allocation = guest_memory_.AllocationSize(physical.allocation_id);
            if (allocation && next.bytes > allocation)
                throw std::invalid_argument("Packed color surface exceeds its allocation");
        }
    }
    if (packed != IsPackedColorBacking(t.captured_memory)) t.read.clear();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    t.input_backing_generation=++late_input_generation_;
#endif
    // A native owner may replace its allocation while keeping a target identity.
    // No delayed copy may retain the previous destination or row layout after that rebind.
    std::lock_guard lock(late_lock_);
    auto it=late_.find(t.data);
    const auto different = [&](const Late& pending) {
        return pending.captured_memory.data != next.data || pending.captured_memory.bytes != next.bytes ||
               pending.captured_memory.pitch != next.pitch || (!t.depth && pending.mirror_lifetime != lifetime);
    };
    if (it != late_.end() && it->second.captured_memory.data && different(it->second)) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        const auto old_generation=it->second.input_generation;const auto before=it->second.delivered;
#endif
        ResetLate(it->second, t);
        it->second.captured_memory = next;
        it->second.mirror_lifetime = lifetime;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        ObserveLateInput(3,old_generation,t.data,0,&it->second,{{next.data,next.bytes},next.pitch},0,presents_,-1,before,0);
#endif
    }
    t.captured_memory=next;
    t.mirror_lifetime=std::move(lifetime);
}
static bool LegacyShaderPreparationEnabled() {
    static const bool enabled = [] {
        const auto* value = std::getenv("TEMP_RECOMP_ASYNC_SHADER_PREPARE");
        return value && std::strcmp(value, "1") == 0;
    }();
    return enabled;
}

bool D3D12Backend::Init(uint32_t width, uint32_t height) {
    const char* strip_policy = std::getenv("TEMP_RECOMP_NATIVE_STRIP_BATCH");
    if (strip_policy && !std::strcmp(strip_policy, "1") && !ext_) {
        strip_batches_.reset(new (std::nothrow) StripBatchState);
        if (strip_batches_)
            draw_bindings_.SetBoundary(this, [](void* owner) {
                static_cast<D3D12Backend*>(owner)->FlushStripBatch();
            });
    }
    guest_w_ = width;
    guest_h_ = height;
    HWND hwnd = static_cast<HWND>(host_.WindowHandle());
    const auto observe_startup = [this](const char* phase) {
        if (!host_heap_frames_[0]) return;
        temp_recomp::ObserveLargeHostAllocations(4u << 20, [&](uintptr_t base, size_t committed) {
            LOGR("host startup allocation %s base %p committed %zu", phase,
                 reinterpret_cast<void*>(base), committed);
        });
    };
    observe_startup("before-device");
    if (!CreateDevice()) return false;
    observe_startup("device-queue");
    unscaled_present_supported_ = temp_recomp::SupportsUnscaledBgraPresent(*dev_.Get());
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    if (!ConfigureDxil()) return false;
#endif
    if (!CreateRootSignature()) return false;
    texture_residency_.Initialize(*dev_.Get());
    if (temp_recomp::IsD3D12HardwareDevice(*factory_.Get(), *dev_.Get()))
        (void)texture_residency_.EnableQueued(*queue_.Get());
    image_decode_allocation_ = {};
    decode_allocation_device_.Reset();
    if (image_decode_enabled_) (void)dev_.As(&decode_allocation_device_);
    texture_allocation_sizes_.Reset();
    if (!CreateSwapChain(hwnd)) return false;
    observe_startup("swap-chain");
    // Extensions/shader hooks and the optional cross-frame history experiment
    // keep their original primary layout. Normal native frames own their heaps.
    adaptive_srv_frames_=!g_extension&&!g_shader_hooks&&!draw_history_.Enabled()&&
        !temp_recomp::NativeSrvHistoryCapacity(std::getenv("TEMP_RECOMP_SRV_HISTORY"));
    if (!CreateHeaps() || !CreateBackBufferViews()) return false;
    bool startup_shader_compiled = false;
    const auto* palette_option = std::getenv("TEMP_RECOMP_COMPACT_PALETTE");
    const bool wants_packed = packed_palette_device_ && image_decode_enabled_ &&
                               palette_option && !std::strcmp(palette_option, "1");
    if (wants_packed && temp_recomp::SupportsCompactPaletteFormats(*dev_.Get())) {
#if __has_include("decode-expand-fast.generated.h") && __has_include("decode-expand-reference.generated.h")
        const auto morton = std::getenv("TEMP_RECOMP_GPU_MORTON");
        const auto shader = temp_recomp::GpuImageDecodeShader(morton) == temp_recomp::GpuImageDecodeHlsl
            ? D3D12_SHADER_BYTECODE{DecodeExpandFast, sizeof(DecodeExpandFast)}
            : D3D12_SHADER_BYTECODE{DecodeExpandReference, sizeof(DecodeExpandReference)};
        const HRESULT status = image_decoder_.Initialize(dev_.Get(), nullptr, true, shader);
#else
        const HRESULT status = image_decoder_.Initialize(dev_.Get(), nullptr, true);
#endif
        if (FAILED(status))
            LOGR("Unified palette decoder unavailable (%08lX), retaining ordinary image decode", (unsigned long)status);
    }
    if(image_decode_enabled_ && !image_decoder_.Ready()){
        const auto source = temp_recomp::GpuImageDecodeShader(std::getenv("TEMP_RECOMP_GPU_MORTON"));
#if TEMP_RECOMP_PREBUILT_IMAGE_DECODER
        const auto shader = source == temp_recomp::GpuImageDecodeHlsl
            ? D3D12_SHADER_BYTECODE{DecodeImageFast, sizeof(DecodeImageFast)}
            : D3D12_SHADER_BYTECODE{DecodeImageReference, sizeof(DecodeImageReference)};
        const HRESULT status = image_decoder_.Initialize(dev_.Get(), nullptr, false, shader);
#else
        ComPtr<ID3DBlob>code,error;int compiled=0;
        HRESULT status=temp_d3d_shader_compile_cached(source.data(),source.size(),"native_image_decode","main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&error,&compiled);
        startup_shader_compiled = compiled != 0;
        if(SUCCEEDED(status))status=image_decoder_.Initialize(dev_.Get(),code.Get());
#endif
        if(FAILED(status)){LOGR("native GPU image decode unavailable, retaining CPU decoder: %08lX",(unsigned long)status);image_decode_enabled_=false;}
    }
    packed_palette_ready_ = wants_packed && image_decoder_.ExpandsPalette();
    if (packed_palette_ready_) LOGR("Native compact palette decoder active");
    if (!CreateFrames()) return false;
    observe_startup("frame-storage");
    LoadSettings();
    bool prepare_vertices = !LegacyShaderPreparationEnabled() && !ext_ && !g_shader_hooks && !UsesSourceStateTables() &&
        !native_recording_ && !draw_history_.Enabled();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    const auto* producer_capture = std::getenv("TEMP_RECOMP_PRODUCER_INPUT_DIR");
    prepare_vertices = prepare_vertices && !(producer_capture && *producer_capture);
#endif
    if (prepare_vertices)
        vertex_shader_generation_.store(startup_shader_compiled ? 2 : 1, std::memory_order_relaxed);
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY && TEMP_RECOMP_NATIVE_INDEXED_PACKER
    if (ordered_geometry_hardware_ && SupportsRecordedGeometry())
        indexed_packers_.Initialize(dev_.Get(), temp_recomp::generated_indexed_packers::Recipes,
                                    temp_recomp::generated_indexed_tails::Tails);
#endif
    const auto history_capacity=temp_recomp::NativeSrvHistoryCapacity(std::getenv("TEMP_RECOMP_SRV_HISTORY"));
    if(history_capacity){
        if(ext_)throw std::invalid_argument("Native SRV history requires the native renderer without an extension");
        srv_history_=std::make_unique<temp_recomp::D3D12SrvHistory>(history_capacity);
        LOGR("native SRV history: bounded %u tables, %zu CPU metadata bytes",srv_history_->Capacity(),srv_history_->MetadataBytes());
    }else LOGR("native SRV history: reference");
    const char* sources=std::getenv("TEMP_RECOMP_SRV_SOURCES");
    use_srv_sources_=sources?std::strcmp(sources,"1")==0:(!ext_&&!srv_history_);
    if(use_srv_sources_){
        if(ext_||srv_history_)throw std::invalid_argument("CPU SRV sources require the native renderer without an extension/history experiment");
        srv_sources_=std::make_unique<temp_recomp::D3D12SrvSourcePool>(dev_.Get());
    }
    LOGR("native CPU SRV sources: %s",use_srv_sources_?"resource-owned":"direct native creation");
    Begin();
    if (attach_host_ui_) {
        std::lock_guard lock(host_bindings_.overlay_lock);
        if (!ui_renderer_.Attach(dev_.Get(), kFrames, DXGI_FORMAT_B8G8R8A8_UNORM, ui_heap_.Get())) {
            LOGE("d3d12: ImGui renderer attachment failed");
            return false;
        }
    }
    // HDR off: the swap chain stays as made and the display is only looked at; wanted, the first present remakes it
    if (host_.HdrMode() == temp_recomp::D3D12HdrMode::Off) {
        ReportOutput(temp_recomp::D3D12HdrMode::Off, display_.RefreshOutput(hwnd, *factory_.Get()), "turned off in settings", S_OK);
    }
    LOGI("d3d12: %ux%u guest, %ux%u window, render scale %.3f", width, height, display_.Width(), display_.Height(), scale_);
    frame_observation_ = temp_recomp::D3D12FrameObservation::Open(*factory_.Get(), *dev_.Get());
    return true;
}

static bool CheckD3D12Init(HRESULT status, const char* operation) {
    if (SUCCEEDED(status)) return true;
    LOGE("D3D12 %s failed: HRESULT %08lX", operation, static_cast<unsigned long>(status));
    return false;
}

bool D3D12Backend::CreateDevice() {
    auto native = temp_recomp::InitializeD3D12Device(
        GetEnvironmentVariableW(L"XBE_D3D12_DEBUG", nullptr, 0) != 0);
    if (native.stage == temp_recomp::D3D12DeviceStage::Factory) return false;
    if (native.stage == temp_recomp::D3D12DeviceStage::Device) {
        LOGE("d3d12: no device");
        return false;
    }
    LOGR("D3D12 adapter: %ls", native.preferred_adapter ? native.adapter.Description : L"default");
    if (!CheckD3D12Init(native.status, "command queue creation")) return false;
    factory_ = std::move(native.factory);
    dev_ = std::move(native.device);
    queue_ = std::move(native.queue);
    tearing_ = native.tearing;
    hardware_target_heap_ = native.preferred_adapter && !(native.adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
    unrestricted_texture_copies_ = temp_recomp::SupportsUnrestrictedTextureCopies(*dev_.Get());
    group_texture_upload_writes_ = temp_recomp::UseGroupedTextureUploadWrites(*dev_.Get());
    packed_palette_device_ = native.preferred_adapter && temp_recomp::CompactPaletteFilteringQualified(native.adapter);
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
    ordered_geometry_hardware_ = temp_recomp::IsD3D12HardwareDevice(*factory_.Get(), *dev_.Get());
#endif
    return true;
}

bool D3D12Backend::CreateSwapChain(HWND hwnd) {
    const auto settings = host_.DisplayPreferences();
    pace_before_present_ = settings.pace_before_present;
    const char* two_with_vsync = std::getenv("TEMP_RECOMP_VSYNC_TWO_DISPLAY_BUFFERS");
    const bool prefer_two = temp_recomp::PreferTwoDisplayBuffers(
        pace_before_present_, settings.frame_cap, settings.windowed, host_bindings_.vsync, tearing_,
        two_with_vsync && std::strcmp(two_with_vsync, "1") == 0);
    return CheckD3D12Init(display_.Create(*factory_.Get(), *queue_.Get(), hwnd, prefer_two, tearing_),
                         "swap-chain creation");
}

HRESULT D3D12Backend::CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE t, uint32_t n, bool visible,
                                  ComPtr<ID3D12DescriptorHeap>& out) {
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = t;
    hd.NumDescriptors = n;
    hd.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    return dev_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&out));
}

bool D3D12Backend::CreateBackBufferViews() {
    if (!CheckD3D12Init(display_.AcquireViews(*dev_.Get(), target_views_.Display(0), target_views_.ColorStride()),
                        "swap-chain buffer acquisition")) return false;
    LOGR("d3d12: display buffers %u", display_.BufferCount());
    return true;
}

bool D3D12Backend::CreateHeaps() {
    if (adaptive_srv_frames_) {
        constexpr uint32_t slots_per_frame = 640;
        ComPtr<ID3D12DescriptorHeap> shared;
        if (!CheckD3D12Init(temp_recomp::CreateD3D12SrvPage(dev_.Get(), kFrames * slots_per_frame, shared),
                            "shared frame SRV heap creation")) return false;
        for (uint32_t i = 0; i < kFrames; ++i) {
            auto& frame = frames_[i];
            auto result = frame.srv_storage.SetInitialRegion(shared, i * slots_per_frame, slots_per_frame);
            if (SUCCEEDED(result)) {
                result = frame.srv_storage.Begin(0, 0, frame.srv, srv_heap_, frame.srv_spills,
                    [this](uint32_t count, auto& heap) {
                        return temp_recomp::CreateD3D12SrvPage(dev_.Get(), count, heap);
                    });
            }
            if (!CheckD3D12Init(result, "frame SRV region initialization")) return false;
        }
        srv_heap_ = frames_[0].srv_storage.Primary();
    } else {
        if (!CheckD3D12Init(temp_recomp::CreateD3D12SrvPage(dev_.Get(), kSrvCount, srv_heap_),
                            "primary SRV heap creation")) return false;
        srv_primary_heap_ = srv_heap_;
    }
    if (!CheckD3D12Init(sampler_pages_.Initialize(*dev_.Get(), kInitialSamplerCount, kSamplerCount),
                        "sampler heap creation") ||
        !CheckD3D12Init(target_views_.Initialize(*dev_.Get()), "target descriptor heap creation"))
        return false;
    if (attach_host_ui_ &&
        !CheckD3D12Init(CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, true, ui_heap_),
                        "UI heap creation")) return false;

    srv_inc_ = dev_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (srv_heap_) srv_addresses_.Reset(*srv_heap_.Get(), srv_inc_);
    return true;
}

bool D3D12Backend::CreateRootSignature() {
    return CheckD3D12Init(temp_recomp::CreateD3D12GraphicsRootSignature(dev_.Get(), root_),
                          "graphics root signature creation");
}

bool D3D12Backend::CreateFrames() {
    LOGR("native CPU diagnostic timings: %s", PerfTimingOn() ? "enabled" : "disabled");
    LOGR("native pipeline state: %s", pipeline_source_ ? "captured source adapter" : "direct native descriptions");
    { const char* value=std::getenv("TEMP_RECOMP_CANONICAL_VERTEX_INPUTS"); LOGR("native vertex input signature: %s",value&&value[0]=='1'&&!value[1]?"canonical (explicit)":"reference"); }
    if (!temp_recomp::ParseUploadArenaBudget(std::getenv("TEMP_RECOMP_UPLOAD_MIB"), upload_budget_))
        throw std::runtime_error("TEMP_RECOMP_UPLOAD_MIB must be auto,16,32 or64");
    if(!temp_recomp::ConfigureDemandUploadBudget(upload_budget_,std::getenv("TEMP_RECOMP_DEMAND_UPLOAD"),
        !g_extension&&!g_shader_hooks&&!draw_history_.Enabled()&&!temp_recomp::NativeSrvHistoryCapacity(std::getenv("TEMP_RECOMP_SRV_HISTORY")),demand_uploads_))
        throw std::invalid_argument("native demand upload budget requires valid policy and TEMP_RECOMP_DEMAND_UPLOAD=0or1");
    const auto recording_requested = std::getenv("TEMP_RECOMP_NATIVE_RECORD_DIR");
    bool paged_start = demand_uploads_ && !UsesSourceStateTables() &&
        !(recording_requested && *recording_requested);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    const auto producer_capture = std::getenv("TEMP_RECOMP_PRODUCER_INPUT_DIR");
    paged_start = paged_start && !(producer_capture && *producer_capture);
#endif
    // Demand pages supply extra space without a mid-draw wait. Start native
    // slots with one page's worth of mapped memory when that path is available.
    if (paged_start)
        upload_budget_.initial = std::min(upload_budget_.initial, temp_recomp::D3D12UploadPages::PreferredPageBytes);
    LOGR("native upload pressure: %s",demand_uploads_?"actual successful spill":"reserved headroom");
    LOGR("native upload pages: %s",demand_uploads_?"bounded reusable scratch":"reference");
    if (diag::Perf()) LOGR("native upload policy: %s, initial %llu max %llu bytes per buffer",
        upload_budget_.adaptive ? "adaptive" : "fixed",
        static_cast<unsigned long long>(upload_budget_.initial),
        static_cast<unsigned long long>(upload_budget_.maximum));
    // A third command allocator is needed from startup. Its upload arena is
    // only needed if neither of the first two arenas has completed in time.
    const auto eager_uploads = (paged_start && reuse_completed_uploads_ &&
                                !g_extension && !g_shader_hooks && !draw_history_.Enabled())
        ? kRegularUploadOwners : kFrames;
    for (auto& f : frames_) {
        if (&f - frames_ >= eager_uploads) continue;
        f.capacity = f.grow_to = upload_budget_.initial;
        const HRESULT hr = temp_recomp::CreateD3D12UploadBuffer(dev_.Get(), f.capacity, f.upload, f.map);
        if (FAILED(hr)) {
            LOGE("native upload arena creation failed: %08lX", static_cast<unsigned long>(hr));
            throw std::runtime_error("native upload arena could not be created/mapped");
        }
        f.upload_gpu = f.upload->GetGPUVirtualAddress();
        if (diag::Perf()) LOGR("native upload arena: cpu %p bytes %llu", static_cast<void*>(f.map),
                               static_cast<unsigned long long>(f.capacity));
    }
    if (!CheckD3D12Init(fence_.Initialize(*dev_.Get()), "frame fence initialization"))
        return false;
    return CheckD3D12Init(cl_.Initialize(*dev_.Get(), *queue_.Get(), fence_),
                           "frame command recording creation");
}

void D3D12Backend::LoadSettings() {
    const auto shape = host_.RenderShape(guest_h_);
    scale_ = shape.scale;
    widen_ = shape.widen;
    visibility_reports_.SetRenderScale(scale_);
    ext_ = g_extension.get();
    draw_bindings_.Reset(!ext_);
    native_surface_memory_=AllowNativeSurfaceMemory(true,ext_!=nullptr);
    LOGR("native surface CPU memory: %s",native_surface_memory_?(surface_memory_source_?"native source views":"GPU-only"):"reference");
    // Native draws reuse an exact table from the current sampler heap.
    const char* sampler_reuse = std::getenv("TEMP_RECOMP_SAMPLER_TABLE_REUSE");
    reuse_sampler_tables_ = sampler_reuse ? std::strcmp(sampler_reuse, "0") != 0
                                          : !ext_ && !g_shader_hooks && !UsesSourceStateTables();
    // Optional same-process measurement only. Both selections remain native;
    // no game hooks, admission retries, normal-play file I/O or extra images.
    if(const char*path=std::getenv("TEMP_RECOMP_SAMPLER_TABLE_CONTROL");path&&*path){
        sampler_comparison_=std::make_unique<temp_recomp::InlineConstantControl>(
            reuse_sampler_tables_?temp_recomp::InlineConstantPolicy::NativeRequired:temp_recomp::InlineConstantPolicy::Reference,
            std::filesystem::path(path));
        reuse_sampler_tables_=sampler_comparison_->Current()==temp_recomp::InlineConstantPolicy::NativeRequired;
    }
    LOGR("native sampler table reuse: %s",reuse_sampler_tables_?"enabled":"disabled");
    ConfigureNativeRecording();
    if (ext_) {
        ext_->Settings();
        ext_->Reset(*this);
    }
}

void D3D12Backend::Begin() {
    feedback_region_.Reset();
    upload_reuse_fence_ = 0;
    if (srv_heap_) srv_addresses_.Reset(*srv_heap_.Get(), srv_inc_);
    bgra_scratch_.Reset();
    command_palettes_.Reset();
    if (strip_batches_) strip_batches_->vertex_constants.Clear();
    queued_vertex_upload_.Clear();
    draw_bindings_.Reset(!ext_);
    if (FAILED(sampler_pages_.Retain(CurrentFrame().sampler_heaps)))
        throw std::runtime_error("native sampler heap unavailable");
    InvalidateSrvTables();
    ID3D12DescriptorHeap* heaps[] = {srv_heap_.Get(), sampler_pages_.Heap()};
    draw_bindings_.InvalidateTables(); OrderedList()->SetDescriptorHeaps(2, heaps);
    draw_bindings_.InvalidateTables(); OrderedList()->SetGraphicsRootSignature(root_.Get());
    bound_rt_ = bound_ds_ = nullptr;
    BeginGpuTiming();
    visibility_reports_.OpenSegmentWithCompletion(cl_.Get(),[&]{return fence_->GetCompletedValue();},
        [&](uint64_t value){WaitFence(value,GpuWaitReason::DeviceFence);});
}

void D3D12Backend::BeginGpuTiming() {
#ifdef TEMP_RECOMP_TRACY
    static const bool requested = [] {
        const char* value = std::getenv("TEMP_RECOMP_GPU_TIMING");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (!requested || gpu_timing_failed_) return;
    if (!gpu_timing_attempted_ && TracyIsConnected) {
        gpu_timing_attempted_ = true;
        auto timers = std::make_unique<temp_recomp::D3D12BatchTimers>();
        const HRESULT hr = timers->Initialize(dev_.Get(), queue_.Get(), fence_.Get());
        if (FAILED(hr)) {
            LOGR("native GPU timing unavailable: %08lX", static_cast<unsigned long>(hr));
            return; // Optional diagnostics must not prevent rendering.
        }
        LOGR("native GPU timing: %u batch slots, %llu readback allocation bytes, frequency %llu; query heap/driver memory additional",
             temp_recomp::D3D12BatchTimers::kCapacity,
             static_cast<unsigned long long>(timers->ReadbackAllocationBytes()),
             static_cast<unsigned long long>(timers->Frequency()));
        TracyPlotConfig("Native GPU batch (ms)", tracy::PlotFormatType::Number, false, false, 0);
        TracyPlotConfig("Native GPU batch frame", tracy::PlotFormatType::Number, true, false, 0);
        TracyPlotConfig("Native GPU batch fence", tracy::PlotFormatType::Number, true, false, 0);
        TracyPlotConfig("Native GPU timing drops", tracy::PlotFormatType::Number, true, false, 0);
        gpu_timers_ = std::move(timers);
    }
    CollectGpuTiming();
    if (gpu_timers_ && !gpu_timing_failed_ && TracyIsConnected) gpu_timers_->Begin(cl_.Get(), frame_);
#endif
}

void D3D12Backend::CollectGpuTiming() {
#ifdef TEMP_RECOMP_TRACY
    if (!gpu_timers_ || gpu_timing_failed_) return;
    const HRESULT hr = gpu_timers_->Collect([this](const auto& sample) {
        // Plot timestamps are collection time, not calibrated GPU timeline positions.
        // A batch is bounded by Submit, so a frame can contain several samples.
        TracyPlot("Native GPU batch (ms)", sample.milliseconds);
        TracyPlot("Native GPU batch frame", static_cast<int64_t>(sample.tag));
        TracyPlot("Native GPU batch fence", static_cast<int64_t>(sample.fence));
        if(sample.submitted_qpc && gpu_queue_timing_samples_<256){
            LARGE_INTEGER observed{},frequency{};uint64_t gpu=0,cpu=0;
            if(QueryPerformanceCounter(&observed)&&QueryPerformanceFrequency(&frequency)&&frequency.QuadPart>0&&
               SUCCEEDED(queue_->GetClockCalibration(&gpu,&cpu))){
                auto timing=temp_recomp::CorrelateGpuQueueTiming(sample.submitted_qpc,uint64_t(observed.QuadPart),
                    sample.begin,sample.end,{gpu,cpu,gpu_timers_->Frequency(),uint64_t(frequency.QuadPart)});
                if(timing){
                    ++gpu_queue_timing_samples_;
                    LOGR("native GPU queue timing: frame %llu fence %llu submit_to_gpu_ms %.6f execution_ms %.6f gpu_to_observation_ms %.6f",
                        static_cast<unsigned long long>(sample.tag),static_cast<unsigned long long>(sample.fence),
                        timing->submit_to_gpu_ms,timing->execution_ms,timing->gpu_to_observation_ms);
                }
            }
        }
    });
    TracyPlot("Native GPU timing drops", static_cast<int64_t>(gpu_timers_->Dropped()));
    if (FAILED(hr)) {
        gpu_timing_failed_ = true;
        LOGR("native GPU timing stopped: %08lX", static_cast<unsigned long>(hr));
    }
#endif
}

// XBE_D3D12_DEBUG: what the debug layer holds against the commands
void D3D12Backend::LogDebugLayerErrors() const {
    ComPtr<ID3D12InfoQueue> queue;
    if (FAILED(dev_.As(&queue))) return;
    const UINT64 count = queue->GetNumStoredMessages();
    for (UINT64 i = count > 20 ? count - 20 : 0; i < count; ++i) {
        SIZE_T bytes = 0;
        if (FAILED(queue->GetMessage(i, nullptr, &bytes)) || !bytes) continue;
        std::vector<uint64_t> storage((bytes + 7) / 8);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
        if (SUCCEEDED(queue->GetMessage(i, message, &bytes)) && message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
            LOGE("d3d12: %.*s", int(message->DescriptionByteLength), message->pDescription);
    }
}

void D3D12Backend::Submit(bool wait, GpuWaitReason reason) {
    FlushStripBatch();
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    dxc_session_.reset();
#endif
    TEMP_XBE_ZONE("Native D3D12 Submit");
    if (!CheckD3D12Init(texture_residency_.MakePendingResident(*dev_.Get()), "sampled texture residency"))
        throw std::runtime_error("native sampled textures could not be made resident");
    if (!CheckD3D12Init(texture_residency_.OrderQueued(), "sampled texture residency dependency"))
        throw std::runtime_error("native sampled texture residency could not be ordered");
    visibility_reports_.BeforeSubmit(cl_.Get());
    const bool timed = gpu_timers_ && gpu_timers_->End(cl_.Get());
    if (const HRESULT closed = cl_.Close(); FAILED(closed)) {
        LOGE("d3d12: command list close: %08lX", static_cast<unsigned long>(closed));
        LogDebugLayerErrors();
        throw std::runtime_error("native GPU command list close failed");
    }
    uint64_t submitted_qpc=0;
    // The explicit trace setting covers every timed submission, including
    // source callbacks that do not request a title-side refresh wait.
    if(timed && gpu_queue_timing_samples_<256){
        static const bool trace=[] {const char*value=std::getenv("TEMP_RECOMP_TRACE_GPU_QUEUE");return value&&std::strcmp(value,"1")==0;}();
        LARGE_INTEGER stamp{};
        if(trace&&QueryPerformanceCounter(&stamp))submitted_qpc=uint64_t(stamp.QuadPart);
    }
    if (FAILED(cl_.SubmitClosed()))
        throw std::runtime_error("native GPU completion signal failed");
    const uint64_t submitted = fence_.Submitted();
    if ((encoded_256_.ready && !encoded_256_.slots.Seal(submitted)) ||
        (encoded_128_.ready && !encoded_128_.slots.Seal(submitted)))
        throw std::runtime_error("Native decoded palette submission refused");
    for (const auto& range : pending_producer_ranges_)
        if (!range->Submitted(submitted)) throw std::logic_error("Queued geometry did not join its submission");
    pending_producer_ranges_.clear();
    visibility_reports_.Submitted(submitted);
    visibility_submission_pending_ = false;
    if(diag::Perf())++g_perf.native_submissions;
    if (timed && !gpu_timers_->Submitted(submitted,submitted_qpc)) gpu_timing_failed_ = true;
    CollectGpuTiming();
    Frame& f = CurrentFrame();
    f.Submitted(submitted);
    if (f.upload_pages.Used() || f.upload_spilled) quiet_upload_spare_.Delayed(presents_);
    texture_upload_tail_.Submitted(storage_frame_, f.fence);
    if (shared_upload_.Resource() && !shared_upload_.Submitted(storage_frame_, submitted))
        throw std::runtime_error("native shared upload submit refused");
    device_work_dirty_=false;
    if (wait) {
        WaitFence(submitted, reason);
        CollectGpuTiming();
        ReclaimCompletedSubmission();
    }
}

void D3D12Backend::RotateCompletionStorage() {
    // The old slot retains every allocator/upload/descriptor owner. Reuse one
    // of the three existing slots;ResetFrame waits its real fence before reset.
    // No present counter,game result or callback is advanced by this rotation.
    if(device_work_dirty_||visibility_reports_.HasOpenSegment()||gpu_timers_||ext_)
        Submit(false);
    else if(FAILED(cl_.Discard()))throw std::runtime_error("Native completion storage list close failed");
    storage_frame_=(storage_frame_+1)%kFrames;
    ResetFrame();
}

bool D3D12Backend::ResetCompletedUploads(uint64_t completed) noexcept {
    if (!CurrentFrame().ResetCompletedUploadPages(completed)) return false;
    texture_upload_tail_.ReleaseScratch(storage_frame_);
    return true;
}

bool D3D12Backend::ReuseCompletedStagingAtDraw() {
    // Only InsertDeviceFence arms this opportunity on its restarted list.
    // Any intervening upload invalidates it. Begin invalidates list-local
    // bindings, and the new draw must drop its per-frame constant address too.
    const auto marker = std::exchange(upload_reuse_fence_, 0);
    auto& frame = CurrentFrame();
    if (!marker || frame.fence != marker || !CanReuseUploadOwner()) return false;
    const auto completed = fence_->GetCompletedValue();
    if (!ResetCompletedUploads(completed)) return false;
    draw_constant_upload_.Clear();
    queued_vertex_upload_.Clear();
    texture_upload_tail_.Collect(completed);
    ResetSharedUpload(frame, completed);
    return true;
}

void D3D12Backend::ReclaimCompletedSubmission() {
    TEMP_XBE_ZONE("Native completed submission reclamation");
    // Caller has closed the list and observed actual completion of all its
    // previously submitted work. Preserve the same allocator/resource lifetime
    // for both a submitted batch and an empty completion request.
    Frame& f = CurrentFrame();
    uint64_t reset_completion = 0;
    {
        TEMP_XBE_ZONE("Native completed allocator reset");
        if (!CheckD3D12Init(cl_.ResetCompletedAllocator(storage_frame_, reset_completion),
                           "completed allocator reset"))
            throw std::runtime_error("Native completed allocator reset failed");
    }
    completion_epoch_=0;
    if(image_resource_retention_epoch_==UINT64_MAX)throw std::overflow_error("Native image retention identity exhausted");
    {
        TEMP_XBE_ZONE("Native completed GPU owner retirement");
        if (!CheckD3D12Init(texture_residency_.CollectCompleted(), "sampled texture residency completion"))
            throw std::runtime_error("native sampled texture residency completion failed");
        if (!f.ReleaseCompletedReferences(reset_completion))
            throw std::runtime_error("Native completed frame ownership release rejected");
        ++image_resource_retention_epoch_;
        draw_constant_upload_.Clear();
        queued_vertex_upload_.Clear();
        const auto completed = fence_.RefreshCompletedValue(reset_completion);
        if (!ResetCompletedUploads(reset_completion))
            throw std::runtime_error("Native completed upload page reset rejected");
        ResetSharedUpload(f, completed);
        texture_upload_tail_.Collect(completed);
    }
    if (FAILED(f.ResetCompletedDescriptors(reset_completion, storage_frame_, *dev_.Get(),
                                          adaptive_srv_frames_ ? nullptr : srv_primary_heap_.Get(), srv_heap_)))
        throw std::runtime_error("native frame SRV storage retirement failed");
    {
        TEMP_XBE_ZONE("Native completed command-list restart");
        if(FAILED(cl_.Restart(storage_frame_)))throw std::runtime_error("Native completed command-list reset failed");
        if(demand_uploads_)GrowCompletedUploadFrame(f);
        Begin();
    }
}

void D3D12Backend::Flush() {
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    dxc_session_.reset();
#endif
    // Begin may open a visibility query or a GPU timer without a draw. Those
    // segments are real GPU work. Extensions retain their submission contract.
    if(device_work_dirty_ || visibility_reports_.HasOpenSegment() || gpu_timers_ || ext_) {
        Submit(true);
        if(native_recording_){visibility_reports_.Collect(fence_->GetCompletedValue());if(!native_recording_->InternalCapture())native_recording_->Flushed();}
        return;
    }
    if(FAILED(cl_.Discard()))throw std::runtime_error("Native empty command-list close failed");
    WaitFence(fence_.Submitted(),GpuWaitReason::ExplicitFlush);
    CollectGpuTiming();
    ReclaimCompletedSubmission();
    if(diag::Perf())++g_perf.empty_flush_reuses;
    if(native_recording_){visibility_reports_.Collect(fence_->GetCompletedValue());if(!native_recording_->InternalCapture())native_recording_->Flushed();}
}

bool D3D12Backend::DeviceBusy() {
    return ReadDeviceProgress().busy;
}

void D3D12Backend::UpdateMemoryRegion(uint32_t slot,const MemoryRegion&region) {
    MemoryRegionBindings::Validate(slot,region);
    if(!SupportsMemoryRegions())throw std::logic_error("Native allocation regions do not support extensions");
    Submit(true); // Old views/resources remain alive through actual GPU completion.
    memory_regions_.Publish(slot,region);
}

DeviceProgress D3D12Backend::ReadDeviceProgress() {
    if (!SupportsDeviceBusy())
        throw std::logic_error("Native device status does not support extensions");

    const auto read_completed = [this] {
        const auto value = fence_->GetCompletedValue();
        if (value == UINT64_MAX) throw std::runtime_error("Native device progress: GPU removed");
        return value;
    };
    auto completed = read_completed();
    auto submitted = fence_.Submitted();
    // One outstanding submission is enough. Repeated polls add no empty fences.
    if (completed >= submitted && device_work_dirty_) {
        Submit(false);
        // Keep allocator/upload/descriptor owners until their existing frame waits.
        if (FAILED(cl_.Restart(storage_frame_)))
            throw std::runtime_error("Native status command-list reset failed");
        Begin();
        submitted = fence_.Submitted();
        completed = read_completed();
    }
    // Busy and the completed value must describe the same observation.
    return {submitted, std::min(completed, submitted), completed < submitted};
}

void D3D12Backend::BeginVisibilityReport(){
    if(!SupportsVisibilityReports())throw std::logic_error("Native visibility extensions unavailable");
    visibility_reports_.Initialize(dev_.Get(),queue_.Get());
    visibility_reports_.Begin(OrderedList(),fence_->GetCompletedValue(),
        [&](uint64_t value){WaitFence(value,GpuWaitReason::DeviceFence);});
    device_work_dirty_=true;
    if(native_recording_)native_recording_->VisibilityBegan(visibility_reports_.ActiveIdentity());
}
VisibilityReport D3D12Backend::EndVisibilityReport(){
    return CloseVisibilityReport(false);
}
VisibilityReport D3D12Backend::CloseVisibilityReport(bool published_work_marker) {
    if(!SupportsVisibilityReports())throw std::logic_error("Native visibility extensions unavailable");
    static const auto policy = temp_recomp::ParseVisibilitySubmissionPolicy(
        std::getenv("TEMP_RECOMP_DEFER_VISIBILITY_SUBMIT"));
    const auto report=visibility_reports_.End(OrderedList());device_work_dirty_=true;
    if(native_recording_)native_recording_->VisibilityEnded(report,[&](auto value){visibility_reports_.ObserveCapture(report,std::move(value));});
    if(diag::Perf())++g_perf.visibility_ends;
    if (temp_recomp::DeferVisibilitySubmission(policy, published_work_marker && !native_recording_)) {
        visibility_submission_pending_ = true;
        if (diag::Perf()) {
            static const bool announced=[] {LOGR("native deferred visibility submission enabled");return true;}();
            (void)announced;
        }
    } else {
        (void)InsertDeviceFence();
    }
    return report;
}
std::optional<VisibilityResult> D3D12Backend::ReadVisibilityReport(VisibilityReport report){
    if(!SupportsVisibilityReports())throw std::logic_error("Native visibility extensions unavailable");
    // A read must make progress even when no later draw/present is issued.
    // Submit the current list once;actual fence completion still gates bytes.
    if (visibility_submission_pending_ && visibility_reports_.NeedsSubmission(report)) {
        (void)InsertDeviceFence();
        if (diag::Perf()) ++g_perf.visibility_read_submissions;
    }
    return visibility_reports_.Read(report,fence_->GetCompletedValue());
}
void D3D12Backend::WaitVisibilityReport(VisibilityReport report){
    if(!SupportsVisibilityReports())throw std::logic_error("Native visibility extensions unavailable");
    if (visibility_submission_pending_ && visibility_reports_.NeedsSubmission(report)) {
        (void)InsertDeviceFence();
        if (diag::Perf()) ++g_perf.visibility_wait_submissions;
    }
    const auto fence=visibility_reports_.LastFence(report);
    if(fence)WaitDeviceFence({fence});
}
DeviceFence D3D12Backend::InsertDeviceFence() {
    if(!SupportsDeviceFences())throw std::logic_error("Native GPU fences do not support extensions");
    // Unlike a busy poll,this marker covers ALL preceding native work,even
    // when an older GPU submission is still pending. No GPU wait is required.
    if(device_work_dirty_){
        Submit(false);
        if(FAILED(cl_.Restart(storage_frame_)))
            throw std::runtime_error("Native fence command-list reset failed");
        Begin();
        const auto& frame = CurrentFrame();
        // Keep the command allocator and descriptor owners attached to the
        // frame. Under upload pressure, a later draw may reuse completed bytes.
        // Shared scratch pages start smaller. Rearm completed storage reuse
        // before another draw needs more backing.
        const auto pressure = SharedUpload(frame) ? temp_recomp::D3D12UploadPages::PreferredPageBytes
                                                 : kUploadReusePressure;
        if (frame.upload_pages.Used() >= pressure && demand_uploads_ && CanReuseUploadOwner() && !UsesSourceStateTables() && !draw_history_.Enabled() && !srv_history_)
            upload_reuse_fence_ = frame.fence;
    }
    return {fence_.Submitted()};
}
bool D3D12Backend::DeviceFencePending(DeviceFence marker) {
    if(!SupportsDeviceFences())throw std::logic_error("Native GPU fences do not support extensions");
    if(marker.value>fence_.Submitted())throw std::invalid_argument("Native GPU fence was not submitted");
    const auto completed=fence_->GetCompletedValue();
    if(completed==UINT64_MAX)throw std::runtime_error("Native GPU fence: device removed");
    return completed<marker.value;
}
bool D3D12Backend::ObserveDeviceFence(DeviceFence marker){
    if(!SupportsDeviceFenceObservation()||!fence_)throw std::logic_error("Concurrent native GPU fence observation unavailable");
    if(marker.value>fence_.Submitted())throw std::invalid_argument("Native GPU fence was not submitted");
    const auto completed=fence_->GetCompletedValue();
    if(completed==UINT64_MAX)throw std::runtime_error("Native GPU fence: device removed");
    return completed<marker.value;
}
void D3D12Backend::WaitDeviceFence(DeviceFence marker) {
    // Waiting for one marker must not submit,flush or wait for later work.
    if(DeviceFencePending(marker))WaitFence(marker.value,GpuWaitReason::DeviceFence);
}

void D3D12Backend::WaitFence(uint64_t value, GpuWaitReason reason) {
    TEMP_XBE_ZONE("Native GPU fence wait");
    TEMP_XBE_ZONE_TEXT(kGpuWaitNames[unsigned(reason)], std::strlen(kGpuWaitNames[unsigned(reason)]));
    // No extra fence reads or clock calls without a refresh hint. No payload allocation.
    const bool timed = PerfTimingOn();
    const auto begin = timed ? PerfClock::now() : PerfClock::time_point{};
    // Only the first still-pending GPU fence after a completed refresh wait
    // uses a1ms sleeping deadline. Completed fences do not consume the hint;
    // all callbacks and publications still require the real completion value.
    // Explicit0/1/10 retain the developer comparison policies.
    static const std::optional<uint32_t>fixed_interval=[]()->std::optional<uint32_t>{
        wchar_t text[16]{};
        const DWORD n=GetEnvironmentVariableW(L"TEMP_RECOMP_GPU_WAIT_PROBE_MS",text,16);
        if(!n){if(diag::Perf())LOGR("native GPU completion wait: refresh-aware sleeping deadline;one pending wait per refresh request");return std::nullopt;}
        auto parsed=n<16?temp_recomp::GpuCompletionProbeInterval(std::wstring_view(text,n)):std::nullopt;
        if(!parsed)throw std::runtime_error("TEMP_RECOMP_GPU_WAIT_PROBE_MS must be 0,1,or10");
        return *parsed;
    }();
    const auto [probe_ms, refresh_hint] = temp_recomp::SelectGpuCompletionWait(
        refresh_completion_wait_hint, fixed_interval, value, [&] { return fence_->GetCompletedValue(); });
    if(timed&&refresh_hint)++g_perf.gpu_waits[unsigned(reason)].refresh_hints;
    static const DWORD spin_us=[]{
        wchar_t text[16]{};const DWORD n=GetEnvironmentVariableW(L"TEMP_RECOMP_GPU_WAIT_SPIN_US",text,16);
        if(!n)return DWORD(0);
        auto parsed=n<16?temp_recomp::GpuCompletionSpinBudget(std::wstring_view(text,n)):std::nullopt;
        if(!parsed)throw std::invalid_argument("TEMP_RECOMP_GPU_WAIT_SPIN_US must be0,100,or250;experimental only");
        if(*parsed&&diag::Perf())LOGR("native bounded GPU completion spin enabled: budget %lu us",static_cast<unsigned long>(*parsed));
        return *parsed;
    }();
    HRESULT hr;
    temp_recomp::GpuCompletionProbe probe;
    {
        // The fence helper uses only native objects. Resume before consuming
        // results or writing guest surfaces after a readback.
        const guest_execution::Park parked;
        if(probe_ms||spin_us)hr=fence_.Wait(value,5000,probe_ms,&probe,spin_us);
        else hr=fence_.Wait(value);
    }
    if(timed&&(probe_ms||spin_us)){auto&metric=g_perf.gpu_waits[unsigned(reason)];metric.probe_timeouts+=probe.event_timeouts;metric.probe_ready_after_timeout+=probe.ready_after_timeout;
        metric.spin_attempts+=probe.spin_attempts;metric.spin_checks+=probe.spin_checks;metric.spin_completed+=probe.spin_completed;metric.spin_exhausted+=probe.spin_exhausted;metric.event_waits+=probe.event_waits;}
    if (timed) {
        const double elapsed = PerfMs(begin);
        auto& metric = g_perf.gpu_waits[unsigned(reason)];
        ++metric.calls;
        metric.milliseconds += elapsed;
        metric.longest_ms = std::max(metric.longest_ms, elapsed);
    }
    if (FAILED(hr)) {
        LOGE("native GPU completion failed: %08lX", static_cast<unsigned long>(hr));
        throw std::runtime_error("native GPU completion failed; guest callbacks must not run");
    }
}

void D3D12Backend::SetFullViewport(uint32_t w, uint32_t h) {
    D3D12_VIEWPORT vp{0, 0, float(w), float(h), 0, 1};
    D3D12_RECT scissor{0, 0, LONG(w), LONG(h)};
    draw_bindings_.Viewports(cl_.Get(), 1, &vp);
    draw_bindings_.Scissors(cl_.Get(), 1, &scissor);
}

// one w x h colour target for a Blit, the draw's bound targets forgotten
void D3D12Backend::SetBlitTarget(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t w, uint32_t h) {
    OrderedList()->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    bound_rt_ = bound_ds_ = nullptr;
    SetFullViewport(w, h);
}

void D3D12Backend::DrainSharedUpload() {
    if (std::exchange(shared_draining_, true)) return;
    producer_pages_ready_.store(false,std::memory_order_release);
    LOGR("shared upload draining: present %llu", (unsigned long long)presents_);
}

void D3D12Backend::ResetSharedUpload(const Frame& frame, uint64_t completed) {
    if (!shared_upload_.Resource()) return;
    if (!shared_upload_.ResetSlot(storage_frame_, frame.fence, completed))
        throw std::runtime_error("native shared upload reset refused");
    shared_serving_ = !shared_draining_;
    shared_first_upload_ = shared_serving_;
    shared_upload_.ProducerPages().Observe(completed);
    if (shared_draining_) shared_upload_.ReturnProducerTail();
    if (shared_draining_ && shared_upload_.ReleaseCompleted(completed))
        LOGR("shared upload retired: present %llu slot %u",
             (unsigned long long)presents_, storage_frame_);
}

void D3D12Backend::TryShareCompletedUploads(uint64_t completed) {
    constexpr uint64_t primary = 3u << 20;
    if (shared_draining_ || shared_upload_.Resource() || completed == UINT64_MAX ||
        !demand_uploads_ || !CanReuseUploadOwner() || UsesSourceStateTables() || draw_history_.Enabled() || srv_history_)
        return;
    size_t ready = 0;
    for (const auto& frame : frames_) {
        if (frame.fence > completed) return;
        if (frame.upload) {
            if (frame.capacity != primary || frame.grow_to != primary ||
                PrimaryUploadCapacity(frame) != primary || frame.upload_spilled) return;
            ++ready;
        }
    }
    if (ready != kRegularUploadOwners) return;
    constexpr uint64_t shared_capacity = (4u << 20) + (512u << 10);
    if (FAILED(shared_upload_.Initialize(dev_.Get(), shared_capacity)))
        return; // Existing completed owners remain available.
    // Only the physical primary storage changes. Scratch pages and
    // logical per-slot budgets keep their original ownership.
    for (auto& frame : frames_) {
        frame.upload.Reset();
        frame.map = nullptr;
        frame.upload_gpu = 0;
        frame.used = 0;
        frame.capacity = frame.grow_to = primary;
    }
    ResetSharedUpload(CurrentFrame(), completed);
    if (shared_upload_.ReserveProducerTail(393216,65536,fence_.Get())) {
        producer_pages_ready_.store(true,std::memory_order_release);
        LOGR("native queued producer upload: active");
    }
    LOGR("shared upload activation: present %llu capacity %llu", (unsigned long long)presents_,
         (unsigned long long)shared_capacity);
}

HRESULT D3D12Backend::TryFramePrimary(Frame& frame, uint64_t capacity, uint64_t size, uint64_t align,
                                     Alloc& allocation) {
    if (!SharedUpload(frame))
        return temp_recomp::TryD3D12PrimaryUpload(dev_.Get(), frame.upload.Get(), frame.map, capacity,
            frame.used, size, align, allocation, &frame.upload_gpu);
    allocation = {};
    if (!std::has_single_bit(align) || align > D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT ||
        frame.used > capacity || frame.used > UINT64_MAX - (align - 1)) return E_INVALIDARG;
    const auto start = (frame.used + align - 1) & ~(align - 1);
    if (start > capacity || size > capacity - start) return S_FALSE;
    if (std::exchange(shared_first_upload_, false) && !shared_upload_.Observe(fence_->GetCompletedValue()))
        return DXGI_ERROR_DEVICE_REMOVED;
    if (!shared_upload_.TryAllocate(size, align, allocation)) {
        if (shared_draining_) return S_FALSE;
        const auto status = shared_upload_.RetryAfterCompletion(
            fence_->GetCompletedValue(), size, align, allocation);
        if (FAILED(status)) return status;
        // A scratch page can handle a temporary miss. Drain only on a real overflow.
        if (status == S_FALSE) return S_FALSE;
    }
    frame.used = start + size;
    return S_OK;
}

bool D3D12Backend::BorrowTextureUploadTail(const Frame& frame, uint64_t bytes, uint64_t completed,
        Alloc& allocation, uint64_t minimum) {
    texture_upload_tail_.Collect(completed);
    if (shared_serving_ && !shared_draining_ && shared_upload_.Observe(completed) &&
        shared_upload_.BorrowTextureTail(bytes, minimum, allocation))
        return true;
    for (const auto& peer : frames_) {
        if (&peer != &frame && peer.grow_to == peer.capacity &&
            texture_upload_tail_.Borrow(peer.upload.Get(), peer.map, peer.upload_gpu, peer.capacity, peer.used,
                peer.fence, completed, storage_frame_, bytes, allocation, minimum)) {
            quiet_upload_spare_.Borrowed(presents_);
            return true;
        }
    }
    return false;
}

D3D12Backend::Alloc D3D12Backend::Upload(uint64_t size, uint64_t align, bool texture_copy) {
    if (upload_reuse_fence_) [[unlikely]] upload_reuse_fence_ = 0;
    Frame& f = CurrentFrame();
    if (!f.upload && !SharedUpload(f)) {
        // No earlier command in this slot can reference an absent arena.
        // A donor that was busy at reset may have completed before first use.
        if (CanReuseUploadOwner()) ReuseUploadOwner(f, fence_->GetCompletedValue());
        if (!f.upload) CreateMissingUploadOwner(f, size);
        GrowCompletedUploadFrame(f);
    }
    g_perf.upload += size;
    Alloc allocation;
    bool spill = false;
    const auto try_primary = [&](uint64_t capacity) {
        return TryFramePrimary(f, capacity, size, align, allocation);
    };
    auto available = PrimaryUploadCapacity(f);
    auto primary = try_primary(available);
    if (primary == S_FALSE && available < f.capacity) {
        texture_upload_tail_.Collect(fence_->GetCompletedValue());
        available = PrimaryUploadCapacity(f);
        if (available == f.capacity) primary = try_primary(available);
    }
    if(primary==S_OK){g_perf.upload_peak=std::max(g_perf.upload_peak,f.used+f.upload_pages.Used());return allocation;}
    bool pages=demand_uploads_&&!ext_&&!g_shader_hooks&&!cap_&&!native_recording_&&!draw_history_.Enabled()&&!srv_history_;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    pages=pages&&!temp_recomp::ObservingConsumerInput();
#endif
    if(pages&&primary==S_FALSE){
        if(size){
            const bool texture_tail = texture_copy && temp_recomp::D3D12TextureUploadTail::SupportsAlignment(align) &&
                !UsesSourceStateTables();
            // Leave space in the existing scratch pages for draws, whose
            // constants and vertices cannot use the copy-only reservation.
            if (texture_tail && reuse_completed_uploads_ && size >= kEarlyTextureLoanMinimum &&
                f.upload_pages.Used() >= kUploadReusePressure &&
                BorrowTextureUploadTail(f, size, fence_->GetCompletedValue(), allocation, kEarlyTextureLoanMinimum))
                return allocation;
            const auto reuse=[&](uint64_t bytes,uint64_t capacity,Alloc&output,bool exact=false){
                if(!reuse_completed_uploads_)return false;
                const auto completed=fence_->GetCompletedValue();
                if(completed==UINT64_MAX)return false;
                const auto remaining = upload_budget_.maximum - f.capacity - f.upload_pages.Bytes();
                Frame* donor = nullptr;
                auto best = exact ? capacity : remaining;
                for (auto& peer : frames_) {
                    if (&peer == &f) continue;
                    const auto fitting = peer.upload_pages.CompletedPageCapacity(completed, peer.fence, capacity, best);
                    if (!fitting || (donor && fitting == best)) continue;
                    donor = &peer;
                    best = fitting;
                    if (best == capacity) break;
                }
                if (donor && f.upload_pages.TakeCompletedPage(donor->upload_pages, completed, donor->fence,
                        bytes, best, output, best != capacity, presents_))
                    return true;
                constexpr uint64_t shared_supplement = 1ull << 20;
                constexpr uint64_t alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
                if (capacity == shared_supplement && SharedUpload(f) && !texture_copy &&
                    !f.upload_pages.HasBorrowedPage() && f.upload_pages.Count() <= 1 &&
                    CanReuseUploadOwner() && !UsesSourceStateTables() && upload_budget_.adaptive &&
                    f.capacity == (3ull << 20) && f.used >= f.capacity - alignment &&
                    shared_upload_.Observe(completed) &&
                    shared_upload_.TryScratchPage(capacity, [&](const Alloc& range) {
                        return f.upload_pages.UseBorrowedPage(range, capacity, bytes, presents_, output);
                    }))
                    return true;
                if (exact) return false;
                if (texture_tail) return BorrowTextureUploadTail(f, bytes, completed, output);

                constexpr auto primary = temp_recomp::D3D12UploadPages::PreferredPageBytes;
                constexpr auto ordinary = temp_recomp::D3D12UploadPages::PreferredSpillPageBytes(primary);
                constexpr uint64_t supplement = 1ull << 20;
                constexpr uint64_t combined = ordinary + supplement;
                if (!CanReuseUploadOwner() || UsesSourceStateTables() || SharedUpload(f) ||
                    !upload_budget_.adaptive || f.capacity != primary || f.upload_pages.Count() ||
                    capacity != ordinary || remaining < combined ||
                    bytes > D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)
                    return false;
                // Leave the next slot available. Borrow only from the
                // earlier completed slot and keep both scratch quotas.
                const auto& peer = frames_[(storage_frame_ + kFrames - 1) % kFrames];
                if (peer.capacity != primary || peer.grow_to != peer.capacity)
                    return false;
                texture_upload_tail_.Collect(completed);
                const auto loan = texture_upload_tail_.PrepareIndependentScratch(peer.upload.Get(),
                    peer.map, peer.upload_gpu, peer.capacity, peer.used, peer.fence, completed);
                if (loan.capacity <= supplement ||
                    f.upload_pages.AllocateSplitFirstPage(dev_.Get(), combined - loan.capacity,
                        loan.range, loan.capacity, bytes, presents_, output) != S_OK)
                    return false;
                texture_upload_tail_.PublishScratch(loan.range, storage_frame_, loan.capacity);
                quiet_upload_spare_.Borrowed(presents_);
                return true;
            };
            const bool small_second_supplement = !SharedUpload(f);
            const auto result=f.upload_pages.Allocate(dev_.Get(),f.capacity,upload_budget_.maximum,size,align,
                allocation,temp_recomp::D3D12UploadOps{},reuse,presents_,true,small_second_supplement,
                [&](uint64_t bytes, uint64_t capacity, Alloc& output) {
                    if (reuse(bytes, capacity, output, true)) return true;
                    constexpr uint64_t supplement = 1ull << 20;
                    if (!CanReuseUploadOwner() || UsesSourceStateTables() || !upload_budget_.adaptive ||
                        !small_second_supplement || f.capacity != temp_recomp::D3D12UploadPages::PreferredPageBytes ||
                        f.upload_pages.Count() != 1 || capacity != supplement)
                        return false;
                    for (const auto& peer : frames_) {
                        if (&peer == &f || peer.capacity != f.capacity || peer.grow_to != peer.capacity)
                            continue;
                        const auto range = texture_upload_tail_.PrepareScratch(peer.upload.Get(), peer.map,
                            peer.upload_gpu, peer.capacity, peer.used, storage_frame_, capacity);
                        if (range.cpu && f.upload_pages.UseBorrowedPage(range, capacity, bytes, presents_, output)) {
                            texture_upload_tail_.PublishScratch(range, storage_frame_);
                            return true;
                        }
                    }
                    return false;
                }, !small_second_supplement);
            if(result==S_OK){++upload_page_hits_;g_perf.upload_peak=std::max(g_perf.upload_peak,f.used+f.upload_pages.Used());return allocation;}
            ++upload_page_fallbacks_;
            // A refused/failed optional page publishes no slice. Use the real
            // original spill allocator and its original failure handling.
        }
    }
    const HRESULT hr = SharedUpload(f)
        ? shared_upload_.AllocateOverflow(dev_.Get(), size, align, f.garbage, allocation, spill)
        : temp_recomp::AllocateD3D12Upload(dev_.Get(), f.upload.Get(), f.map,
            available, f.used, size, align, f.garbage, allocation, spill,temp_recomp::D3D12UploadOps{},&f.upload_gpu);
    if (SharedUpload(f) && spill && SUCCEEDED(hr)) DrainSharedUpload();
    if (spill) {
        g_perf.overflow++;
        const auto logical=f.capacity+f.upload_pages.Bytes();
        f.grow_to = std::max(f.grow_to, pages
            ?temp_recomp::UploadArenaGrowth(upload_budget_,upload_budget_.initial,std::max(size,logical+1))
            :temp_recomp::UploadArenaGrowth(upload_budget_,f.capacity,std::max(size,f.capacity+1)));
    }
    if (FAILED(hr)) {
        LOGE("d3d12: upload buffer of %llu bytes not made, hr %08lX, device removed reason %08lX",
             (unsigned long long)size, (unsigned long)hr, (unsigned long)dev_->GetDeviceRemovedReason());
        // Previous draws, and earlier allocations of the current draw, can still
        // reference every byte in this arena. Neither wrap nor Flush is safe here.
        throw std::runtime_error("native upload allocation failed; pending uploads preserved");
    }
    if (!spill) g_perf.upload_peak = std::max(g_perf.upload_peak, f.used);
    else f.upload_spilled=true;
    if(pages&&!spill)g_perf.upload_peak=std::max(g_perf.upload_peak,f.used+f.upload_pages.Used());
    return allocation;
}

uint32_t D3D12Backend::AllocSrvSlots(uint32_t n) {
    Frame& f = CurrentFrame();
    temp_recomp::D3D12SrvAllocation allocation;
    temp_recomp::D3D12CompletedSrvSpill loan;
    const HRESULT hr = temp_recomp::AllocateD3D12SrvSlots(f.srv,srv_heap_,f.srv_spills,
        n,2048,allocation,[this,&f,&loan](uint32_t count,ComPtr<ID3D12DescriptorHeap>& heap) {
            bool reuse = !ext_ && !g_shader_hooks && !cap_ &&
                !native_recording_ && !draw_history_.Enabled() && !srv_history_ && !UsesSourceStateTables();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            reuse = reuse && !temp_recomp::ObservingConsumerInput();
#endif
            if (reuse) {
                const auto completed = fence_->GetCompletedValue();
                for (auto& previous : frames_) {
                    if (&previous == &f) continue;
                    if (loan.Find(previous.srv_spills, previous.fence, completed, count, heap)) {
                        return S_OK;
                    }
                }
            }
            return temp_recomp::CreateD3D12SrvPage(dev_.Get(),count,heap);
        });
    if (FAILED(hr)) throw std::runtime_error("native descriptor allocation failed; pending descriptors preserved");
    if(adaptive_srv_frames_)f.srv_storage.Observe(n);
    if (allocation.heap_changed) {
        loan.Commit();
        srv_addresses_.Reset(*srv_heap_.Get(), srv_inc_);
        LOG_FIRST(4,"d3d12: descriptor overflow uses fence-owned page (2048 views)");
        InvalidateSrvTables();
        ID3D12DescriptorHeap* heaps[]={srv_heap_.Get(),sampler_pages_.Heap()};
        draw_bindings_.InvalidateTables(); OrderedList()->SetDescriptorHeaps(2,heaps);
        // All four callers set both descriptor tables after allocation. Root
        // CBVs,PSO,render targets,viewport and upload offsets remain intact.
    }
    return allocation.slot;
}

uint32_t D3D12Backend::AllocSamplerTable() {
    temp_recomp::D3D12SamplerAllocation allocation;
    const HRESULT hr = sampler_pages_.Allocate(*dev_.Get(), CurrentFrame().sampler_heaps, allocation);
    if (FAILED(hr)) throw std::runtime_error("native sampler allocation failed; pending pages preserved");
    if (allocation.heap_changed) {
        samplers_.clear(); // Cached slots belonged to the previous heap.
        blit_sampler_slot_.reset();
        sampler_table_.Invalidate();
        LOG_FIRST(4,"d3d12: sampler overflow uses fence-owned page");
        ID3D12DescriptorHeap* heaps[]={srv_heap_.Get(),sampler_pages_.Heap()};
        draw_bindings_.InvalidateTables(); OrderedList()->SetDescriptorHeaps(2,heaps);
    }
    return allocation.slot;
}

void D3D12Backend::Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES want) {
    // A potentially mutating command invalidates known coverage even when
    // the resource already has the requested write state.
    if (feedback_region_.Tracks(r) &&
        (want == D3D12_RESOURCE_STATE_RENDER_TARGET || want == D3D12_RESOURCE_STATE_COPY_DEST ||
         want == D3D12_RESOURCE_STATE_UNORDERED_ACCESS || want == D3D12_RESOURCE_STATE_RESOLVE_DEST))
        feedback_region_.Reset();
    TransitionResource(r, cur, want);
}

void D3D12Backend::TransitionResource(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur,
                                      D3D12_RESOURCE_STATES want) {
    device_work_dirty_=true; // Copy controllers may reuse an already matching state.
    // Every write asks for its state first, also when the resource already has it.
    if (!averaged_sources_.empty() &&
        (want == D3D12_RESOURCE_STATE_RENDER_TARGET || want == D3D12_RESOURCE_STATE_COPY_DEST ||
         want == D3D12_RESOURCE_STATE_UNORDERED_ACCESS || want == D3D12_RESOURCE_STATE_RESOLVE_DEST ||
         want == D3D12_RESOURCE_STATE_DEPTH_WRITE))
        std::erase(averaged_sources_, r);
    if (cur == want) return;
    const auto b = temp_recomp::D3D12ResourceTransitionBarrier(r, cur, want);
    List()->ResourceBarrier(1, &b);
    cur = want;
}

std::pair<D3D12Backend::TargetIterator, bool> D3D12Backend::InsertTarget(uint64_t key, Target&& target) {
    const auto address = target.data;
    target_usage_.Retain(address, frame_);
    try {
        auto result = targets_.try_emplace(key, std::move(target));
        if (!result.second) target_usage_.Release(address);
        return result;
    } catch (...) {
        target_usage_.Release(address);
        throw;
    }
}

void D3D12Backend::EraseTarget(TargetIterator target) {
    feedback_region_.Dirty(target->second.res.Get());
    std::erase(averaged_sources_, target->second.res.Get());
    if (target->second.down) CurrentFrame().garbage.push_back(std::move(target->second.down));
    if (target->second.signed_copy) CurrentFrame().garbage.push_back(std::move(target->second.signed_copy));
    target_usage_.Release(target->second.data);
    targets_.erase(target);
}

// a resized target gives back its view and its resources
void D3D12Backend::ReleaseTarget(TargetIterator it) {
    FlushStripBatch();
    const auto& target = it->second;
    target_views_.Retire(CurrentFrame().garbage, target.depth, target.view, target.res, target.fb);
    if (bound_rt_ == &it->second || bound_ds_ == &it->second) bound_rt_ = bound_ds_ = nullptr;
    if (draw_rt_ == &it->second) draw_rt_ = nullptr;
    if (draw_ds_ == &it->second) draw_ds_ = nullptr;
    EraseTarget(it);
}

// the console's frame drawn wider so an ultrawide display shows more world; every other target keeps its size,
// so shadow maps and post-process chains are untouched
uint32_t D3D12Backend::WidenedGuestWidth() const {
    return std::max(guest_w_, uint32_t(std::lround(guest_w_ * widen_)));
}

bool D3D12Backend::IsFrameTarget(const Target& t) const { return t.gw == guest_w_ && t.gh == guest_h_; }

bool D3D12Backend::DescribeGuestTexture(uint32_t header, TextureDesc& description) const {
    return temp_recomp::xbox_texture::ReadTextureHeader(header, description,
        [this](uint32_t address) { return guest_memory_.Read32(address); },
        [this](uint32_t address) { return guest_memory_.ResolvePhysical(address); });
}

void D3D12Backend::ReadSurfaceExtent(const Surface& surface, uint32_t& width, uint32_t& height) const {
    if (SurfaceDescribed(surface.native)) {
        if (!ValidSurfaceDescription(surface.native))
            throw std::invalid_argument("Invalid native surface dimensions");
        width = surface.native.width;
        height = surface.native.height;
        return;
    }
    TextureDesc description;
    if (DescribeGuestTexture(surface.header, description)) {
        width = description.width;
        height = description.height;
    } else {
        width = 640;
        height = 480;
    }
}

uint32_t D3D12Backend::ReadSurfaceIdentity(const Surface& surface) const {
    return SurfaceDescribed(surface.native) ? surface.native.identity : guest_memory_.ResolvePhysical(surface.data);
}

// the guest pixel space a draw maps onto: the surface's own, widened and centred when the frame target is bound
GuestExtent D3D12Backend::BoundExtent(const Surface& s) const {
    GuestExtent e;
    ReadSurfaceExtent(s, e.w, e.h);
    const Target* t = bound_rt_ ? bound_rt_ : bound_ds_;
    if (t && t->dx != 0 && t->gw == e.w && t->gh == e.h) {
        e.dx = t->dx;
        e.w = t->gw + uint32_t(std::lround(t->dx * 2));
    }
    return e;
}

void D3D12Backend::SetTargetDimensions(Target& t, float sc) const {
    // the frame keeps its guest extent: only the pixels behind it grow, and the viewport fold's offset moves
    // the world to the new centre, which leaves the console's 640 x 480 view of itself untouched
    uint32_t gw = IsFrameTarget(t) ? WidenedGuestWidth() : t.gw;
    t.dx = (gw - t.gw) / 2.0f;
    t.w = std::max(1u, uint32_t(std::lround(gw * sc)));
    t.h = std::max(1u, uint32_t(std::lround(t.gh * sc)));
}


SurfaceDepthFormat NativeDepthFormat(DXGI_FORMAT storage) {
    if (storage == DXGI_FORMAT_R32_TYPELESS) return SurfaceDepthFormat::F16;
    if (storage == DXGI_FORMAT_R32G8X24_TYPELESS) return SurfaceDepthFormat::F24Stencil8;
    return SurfaceDepthFormat::Fixed;
}

uint32_t XboxDepthContainerFormat(const Surface& s) {
    return s.format ? (s.format >> 8) & 0xff : uint32_t(s.storage.image.layout_token);
}

uint8_t XboxDepthBits(const Surface& s) {
    const auto format = XboxDepthContainerFormat(s);
    return s.storage.depth_format == SurfaceDepthFormat::F16 || temp_recomp::IsDepth16(format) ||
           temp_recomp::IsFloat16Depth(format) ? 16 : 24;
}

DXGI_FORMAT DepthStorage(const Surface& s) {
    if (s.storage.depth_format == SurfaceDepthFormat::F16) return DXGI_FORMAT_R32_TYPELESS;
    if (s.storage.depth_format == SurfaceDepthFormat::F24Stencil8) return DXGI_FORMAT_R32G8X24_TYPELESS;
    const auto format = XboxDepthContainerFormat(s);
    switch (format) {
        case 0x2d: case 0x31: return DXGI_FORMAT_R32_TYPELESS;
        case 0x2b: case 0x2f: return DXGI_FORMAT_R32G8X24_TYPELESS;
        default: return DXGI_FORMAT_R24G8_TYPELESS;
    }
}

using temp_recomp::DepthView;

DXGI_FORMAT DepthSample(DXGI_FORMAT storage) {
    switch (storage) {
        case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
        case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        default: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    }
}

using temp_recomp::StencilSample;

// the host texture of a new target, at render scale or the extension's
bool D3D12Backend::CreateTargetResource(Target& t, const Surface& s) {
    float sc = scale_;
    if (ext_) ext_->MakeTarget(s, t.depth, t.gw, t.gh, sc, t.fmt);
    SetTargetDimensions(t, sc);
    if (t.depth) {
        t.depth_storage = DepthStorage(s);
        t.depth_bits = XboxDepthBits(s);
    }
    return AllocateTarget(t);
}

bool D3D12Backend::AllocateTarget(Target& t) {
    const auto plan = temp_recomp::PlanD3D12RenderTarget(t.w, t.h,
        t.depth ? t.depth_storage : t.fmt,
        t.depth ? DepthView(t.depth_storage) : DXGI_FORMAT_UNKNOWN);
    t.state = plan.initial_state;
    // EnsureTarget and ImportTarget record a full initialization in
    // CreateTargetView before any draw, readback or copy can use this resource.
    const bool initialize_on_gpu = hardware_target_heap_ && !ext_ && !g_shader_hooks && !UsesSourceStateTables();
    return SUCCEEDED(temp_recomp::CreateD3D12RenderTarget(*dev_.Get(), plan, t.res, initialize_on_gpu));
}

// a view from the free pool, cleared; false when the pool is empty
bool D3D12Backend::CreateTargetView(Target& t, bool clear) {
    if (!target_views_.HasRoom(t.depth)) return false;
    // Finish any deferred draws before taking a descriptor from the pool.
    auto* commands = clear ? List() : nullptr;
    t.view = target_views_.Take(t.depth);
    const auto view = t.depth ? target_views_.Depth(t.view) : target_views_.Color(t.view);
    temp_recomp::CreateD3D12RenderTargetView(*dev_.Get(), t.res.Get(), view,
        t.depth ? t.depth_storage : DXGI_FORMAT_UNKNOWN, commands);
    return true;
}

// targets_ key of a surface's colour or depth target
uint64_t TargetMapKey(uint32_t data, bool depth) { return uint64_t(data) << 1 | (depth ? 1 : 0); }

// a smaller depth surface's console size, above the address bits
constexpr int kKeyWidthShift = 34;
constexpr int kKeyHeightShift = 48;

// a smaller depth surface laid on the depth buffer's memory is a target of its own
uint64_t D3D12Backend::SizedTargetKey(uint32_t data, bool depth, uint32_t gw, uint32_t gh) const {
    uint64_t key = TargetMapKey(data, depth);
    bool small_depth = depth && (gw != guest_w_ || gh != guest_h_);
    if (!small_depth) return key;
    return key | uint64_t(gw) << kKeyWidthShift | uint64_t(gh) << kKeyHeightShift;
}

// alt: the extension's bits of the key
D3D12Backend::TargetSlot D3D12Backend::FindTargetSlot(const Surface& s, bool depth, uint64_t alt) {
    TargetSlot slot;
    slot.data = ReadSurfaceIdentity(s);
    if(diag::Perf()&&SurfaceDescribed(s.native))++g_perf.native_surface_targets;
    ReadSurfaceExtent(s, slot.gw, slot.gh);
    slot.key = SizedTargetKey(slot.data, depth, slot.gw, slot.gh) | alt;
    slot.it = targets_.find(slot.key);
    slot.sized = slot.it != targets_.end() && slot.it->second.gw == slot.gw && slot.it->second.gh == slot.gh;
    return slot;
}

// the surface's target at its size, null when there is none
Target* D3D12Backend::FindTarget(const Surface& s, bool depth) {
    if (!SurfaceBound(s)) return nullptr;
    if(!UsesSourceStateTables())ValidateNativeSurface(s,SupportsHostSurfaceTargets(),depth);
    if(SurfaceDescribed(s.native)&&(!SupportsHostSurfaceTargets()||!ValidSurfaceDescription(s.native)))throw std::invalid_argument("Unsupported native surface target");
    uint64_t alt = 0;
    if (ext_ && !ext_->TargetKey(s, depth, alt)) return nullptr;
    TargetSlot slot = FindTargetSlot(s, depth, alt);
    if (!slot.sized || TargetBackingReclaimed(slot.it->second) ||
        (depth && slot.it->second.depth_storage != DepthStorage(s))) return nullptr;
    CaptureTargetBacking(slot.it->second,s);
    target_usage_.Record(slot.data, depth, frame_);
    return &slot.it->second;
}

// the surface's target, made again at its size when that changed
Target* D3D12Backend::EnsureTarget(const Surface& s, bool depth, bool validated) {
    if (!SurfaceBound(s)) return nullptr;
    if (!validated) {
        if (!UsesSourceStateTables()) ValidateNativeSurface(s, SupportsHostSurfaceTargets(), depth);
        if (SurfaceDescribed(s.native) && (!SupportsHostSurfaceTargets() || !ValidSurfaceDescription(s.native)))
            throw std::invalid_argument("Unsupported native surface target");
    }
    uint64_t alt = 0;
    if (ext_ && !ext_->TargetKey(s, depth, alt)) return nullptr;
    TargetSlot slot = FindTargetSlot(s, depth, alt);
    target_usage_.Record(slot.data, depth, frame_);
    if (slot.sized && !TargetBackingReclaimed(slot.it->second) &&
        (!depth || slot.it->second.depth_storage == DepthStorage(s))) {
        CaptureTargetBacking(slot.it->second, s);
        return &slot.it->second;
    }
    const bool replacing = slot.it != targets_.end();
    if (!replacing && !ext_ && !target_views_.HasRoom(depth)) return nullptr;
    Target t;
    t.depth = depth;
    t.gw = slot.gw;
    t.gh = slot.gh;
    if (!CreateTargetResource(t, s)) return nullptr;
    // Keep the previous pixels and descriptor if the new allocation fails.
    if (replacing) ReleaseTarget(slot.it);
    t.data = slot.data;
    t.bytes = GuestPitch(slot.gw) * slot.gh;
    if (depth) t.bytes = slot.gw * slot.gh * 4;
    t.memory_source=surface_memory_source_.get();t.native_memory=native_surface_memory_;CaptureTargetBacking(t,s);
    t.epoch = TargetEpoch(t);
    if (!depth) t.sig = TargetSignature(t, guest_memory_);
    // Keep the GPU texture owned before its initialization records commands.
    const auto [at, inserted] = InsertTarget(slot.key, std::move(t));
    if (!inserted) throw std::logic_error("Native render target already exists");
    try {
        if (CreateTargetView(at->second)) {
            ++g_perf.targets;
            return &at->second;
        }
    } catch (...) {
        EraseTarget(at);
        throw;
    }
    EraseTarget(at);
    return nullptr;
}

// The depth target of a draw or clear. The console also takes a depth buffer larger than the colour surface, and stores
// its values in the colour surface's layout. The host needs equal sizes, so that use is a depth target of its own.
Target* D3D12Backend::EnsureDepthTarget(const State& s, bool validated) {
    const auto& color = s.rt.native;
    const auto& depth = s.zs.native;
    if (!SurfaceDescribed(color) || !SurfaceDescribed(depth) || color.width > depth.width || color.height > depth.height ||
        (color.width == depth.width && color.height == depth.height))
        return EnsureTarget(s.zs, true, validated);
    Surface sized;
    sized.data = s.zs.data;
    sized.format = XboxDepthContainerFormat(s.zs) << 8;
    sized.native = depth;
    sized.native.width = color.width;
    sized.native.height = color.height;
    sized.storage.depth_format = NativeDepthFormat(DepthStorage(s.zs));
    return EnsureTarget(sized, true, validated);
}

#include "retained_target_projection.inc"
#include "retained_gpu_target.inc"

bool D3D12Backend::BindTargets(const State& s, bool targets_validated) {
    Target* rt = EnsureTarget(s.rt, false, targets_validated);
    const auto& pipeline = Pipeline(s);
    Target* ds = pipeline.depth_enabled || pipeline.stencil_enabled ? EnsureDepthTarget(s, targets_validated) : nullptr;
    if (rt && ds && (rt->w != ds->w || rt->h != ds->h)) ds = nullptr;
    return BindResolvedTargets(s, rt, ds);
}

bool D3D12Backend::BindResolvedTargets(const State& s, Target* rt, Target* ds) {
    if (!rt && !ds) return false;
    if (rt) {
        UploadCpuTargetWrites(*rt, s.rt);
        // Binding alone does not write. Track actual draw coverage separately.
        TransitionResource(rt->res.Get(), rt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        rt->drawn = true;
    }
    if (ds) {
        Transition(ds->res.Get(), ds->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        ds->drawn = true;
    }
    if (rt != bound_rt_ || ds != bound_ds_) {
        D3D12_CPU_DESCRIPTOR_HANDLE rh = rt ? target_views_.Color(rt->view) : D3D12_CPU_DESCRIPTOR_HANDLE{};
        D3D12_CPU_DESCRIPTOR_HANDLE dh = ds ? target_views_.Depth(ds->view) : D3D12_CPU_DESCRIPTOR_HANDLE{};
        OrderedList()->OMSetRenderTargets(rt ? 1 : 0, rt ? &rh : nullptr, FALSE, ds ? &dh : nullptr);
        bound_rt_ = rt;
        bound_ds_ = ds;
    }
    return true;
}

// Select the depth-copy shader from the actual guest surface formats.
ID3D12PipelineState* D3D12Backend::EnsureDepthCopyPipeline(const Target& src, const Target& dst) {
    using Pass = temp_recomp::D3D12FullscreenPass;
    const bool src_f24 = src.depth_storage == DXGI_FORMAT_R32G8X24_TYPELESS;
    const bool dst_f24 = dst.depth_storage == DXGI_FORMAT_R32G8X24_TYPELESS;
    if (src_f24 != dst_f24 && (src.depth_bits != 24 || dst.depth_bits != 24))
        throw std::invalid_argument("F24 color-alias copies require 24-bit depth on both surfaces");

    const auto pass = src_f24 == dst_f24 ? Pass::DepthCopy :
        src_f24 ? Pass::DepthF24ToUnorm : Pass::DepthUnormToF24;
    return EnsureFullscreenPipeline(pass, DepthView(dst.depth_storage));
}

// src's depth drawn into dst's depth buffer
void D3D12Backend::DrawDepthCopy(Target& src, Target& dst, ID3D12PipelineState* pso) {
    if (cap_) fprintf(cap_, "%04u depth copy %08X %ux%u to %08X %ux%u\n", cap_i_++, src.data, src.gw, src.gh, dst.data,
                      dst.gw, dst.gh);
    Transition(src.res.Get(), src.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(dst.res.Get(), dst.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    D3D12_CPU_DESCRIPTOR_HANDLE dh = target_views_.Depth(dst.view);
    OrderedList()->OMSetRenderTargets(0, nullptr, FALSE, &dh);
    SetFullViewport(dst.w, dst.h);
    uint32_t slot = AllocSrvSlots(1);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DepthSample(src.depth_storage);
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    dev_->CreateShaderResourceView(src.res.Get(), &sv, srv_addresses_.Cpu(slot));
    Alloc cb = Upload(256, 256);
    DrawFullScreen(pso, cb.gpu, slot);
    dst.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}

static void ObserveImageBinding(const ImageView&,ImageBindingUse);
// a depth buffer drawn as colour into another depth buffer's memory: copied as depth
bool D3D12Backend::DepthCopy(const State& s) {
    TextureDesc d;
    if(ImageBound(s.images[0])){
        const auto&image=s.images[0];const auto&info=image.description;
        if(!SurfaceBound(s.rt) || info.shadow || (info.flags&ImageCube) || info.depth!=1)return false;
        d.data=image.identity;d.width=info.width;d.height=info.height;
    }else if (!SurfaceBound(s.rt) || !s.textures[0] || !DescribeGuestTexture(s.textures[0], d) || Format(d.format).depth || d.cube || d.depth != 1)return false;
    uint32_t gw;
    uint32_t gh;
    ReadSurfaceExtent(s.rt, gw, gh);
    const auto di = targets_.find(SizedTargetKey(ReadSurfaceIdentity(s.rt), true, gw, gh));
    if (di == targets_.end()) return false;
    const auto si = targets_.find(SizedTargetKey(d.data, true, d.width, d.height));
    if (si == targets_.end() || di == si) return false;
    Target& dst = di->second;
    Target& src = si->second;
    ID3D12PipelineState* pso = EnsureDepthCopyPipeline(src, dst);
    if (!pso) return false;
    if(ImageBound(s.images[0]))ObserveImageBinding(s.images[0],ImageBindingUse::Target);
    DrawDepthCopy(src, dst, pso);
    return true;
}

// the pixels the CPU changed since the last Sync, opaque, the rest 0; t.read takes them
std::vector<uint8_t> LatchCpuChanges(Target& t, const temp_recomp::D3D12GuestMemory& guest_memory) {
    std::vector<uint8_t> px(t.read.size(), 0);
    if(t.native_memory){
        if(!temp_recomp::MergeSurfaceRows(TargetMemory(t),t.gw,t.gh,t.read,px,false))throw std::invalid_argument("Invalid surface overlay spans");
        return px;
    }
    uint32_t guest_pitch = GuestPitch(t.gw);
    const uint8_t* guest = guest_memory.Map(t.data);
    for (uint32_t y = 0; y < t.gh; y++) {
        for (uint32_t x = 0; x < t.gw; x++) {
            const uint8_t* c = guest + size_t(y) * guest_pitch + x * 4;
            size_t i = (size_t(y) * t.gw + x) * 4;
            if (!std::memcmp(c, &t.read[i], 4)) continue;
            std::memcpy(&t.read[i], c, 4);
            std::memcpy(&px[i], c, 3);
            px[i + 3] = 255;
        }
    }
    return px;
}

// BGRA pixels into a new w x h texture, left as a shader resource; null when the texture or its upload is not made
template<class FillRows>
ComPtr<ID3D12Resource> D3D12Backend::CreatePixelTexture(uint32_t w, uint32_t h, FillRows&& fill_rows) {
    const bool reuse_allowed = UseNativeBgraUpload();
    auto* retained = reuse_allowed ? bgra_scratch_.Find(w, h) : nullptr;
    ComPtr<ID3D12Resource> tex = retained;
    if (!retained) {
        D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC td = Texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, w, h);
        HRESULT hr = dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(&tex));
        if (FAILED(hr)) {
            static std::atomic<int> logged{0};
            if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
                LOGE("d3d12: %ux%u pixel texture not made, hr %08lX, device removed reason %08lX", w, h, (unsigned long)hr,
                     (unsigned long)dev_->GetDeviceRemovedReason());
            }
            return nullptr;
        }
    }
    uint32_t row = UploadPitch(w * 4);
    Alloc a = Upload(uint64_t(row) * h, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    if (!a.cpu) return nullptr;
    // Retain the destination before staging CPU rows. A prepared overlay can
    // then update its CPU snapshot with all fallible GPU allocation finished.
    auto& garbage = CurrentFrame().garbage;
    const auto texture_owner = garbage.size();
    if (!retained) garbage.push_back(tex);
    try {
        fill_rows(temp_recomp::SurfaceMemoryView{{a.cpu, size_t(row) * h}, row});
    } catch (...) {
        if (!retained) garbage.erase(garbage.begin() + texture_owner);
        throw;
    }
    D3D12_RESOURCE_STATES state = retained ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE :
        D3D12_RESOURCE_STATE_COPY_DEST;
    Transition(tex.Get(), state, D3D12_RESOURCE_STATE_COPY_DEST);
    temp_recomp::RecordFullBgraSurface(*List(), *tex.Get(), a, w, h, row);
    Transition(tex.Get(), state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (reuse_allowed) bgra_scratch_.Remember(w, h, tex.Get());
    return tex;
}

void StageBgraRows(std::span<const uint8_t> pixels, uint32_t pitch, uint32_t width,
                   uint32_t height, temp_recomp::SurfaceMemoryView upload) {
    const size_t bytes = size_t(width) * 4;
    for (uint32_t y = 0; y < height; ++y)
        std::memcpy(upload.bytes.data() + size_t(y) * upload.pitch, pixels.data() + size_t(y) * pitch, bytes);
}

ComPtr<ID3D12Resource> D3D12Backend::CreatePixelTexture(std::span<const uint8_t> px, uint32_t pitch,
                                                       uint32_t w, uint32_t h) {
    return CreatePixelTexture(w, h, [&](temp_recomp::SurfaceMemoryView upload) {
        StageBgraRows(px, pitch, w, h, upload);
    });
}

template<class FillRows>
void D3D12Backend::UploadColorTarget(Target& target, uint32_t width, uint32_t height,
                                    const float uv[4], bool overlay, SurfaceWriteRevision write,
                                    FillRows&& fill) {
    if (TryDirectBgraSurface(target, width, height, uv, overlay, fill)) {
        target.epoch = write.epoch;
        target.sig = write.signature;
        target.scanout_seed_pending = false;
        return;
    }
    const BlitOptions options{.alpha = true, .mul = 1 / target.range, .rtv = target.fmt, .over = overlay};
    PreparedBlit blit{};
    auto texture = CreatePixelTexture(width, height, [&](temp_recomp::SurfaceMemoryView upload) {
        blit = PrepareBlit(uv, options);
        if (!blit.pipeline) throw std::runtime_error("Could not prepare colour target upload pipeline");
        fill(upload);
    });
    if (!texture) throw std::runtime_error("Could not stage colour target upload");

    Transition(target.res.Get(), target.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    SetBlitTarget(target_views_.Color(target.view), target.w, target.h);
    RecordBlit(texture.Get(), kBgra, blit);
    // Publish only the revision observed before staging. A more recent CPU
    // write must still be considered on the next bind.
    target.epoch = write.epoch;
    target.sig = write.signature;
    target.scanout_seed_pending = false;
}

void D3D12Backend::UploadColorRows(Target& target, uint32_t width, uint32_t height, const float uv[4],
                                  SurfaceWriteRevision write, std::span<const uint8_t> pixels, uint32_t pitch) {
    UploadColorTarget(target, width, height, uv, false, write, [&](temp_recomp::SurfaceMemoryView upload) {
        StageBgraRows(pixels, pitch, width, height, upload);
    });
}

void D3D12Backend::UploadCpuTargetWrites(Target& target, const Surface& surface) {
    if (auto write = PendingCpuWrite(target, guest_memory_)) UploadTarget(target, surface, write);
}

// CPU pixels of a color surface into its host target, scaled.
void D3D12Backend::UploadTarget(Target& t, const Surface& s, std::optional<SurfaceWriteRevision> pending) {
    const auto write = pending ? *pending : SurfaceWriteRevision{TargetEpoch(t), TargetSignature(t, guest_memory_)};
    if (TryNativeSurfaceUpload(t, s, write)) return;
    if (!UsesSourceStateTables()) throw std::runtime_error("Native surface upload unavailable;source fallback is unavailable");
    ++g_perf.surface_upload_fallbacks;
    ++g_perf.rtups;
    TextureDesc d;
    if (!DescribeGuestTexture(s.header, d) || Format(d.format).depth) return;
    const float uv[4] = {0, 0, 1, 1};
    bool overlay = !t.drawn && d.width == t.gw && d.height == t.gh && t.read.size() == size_t(t.gw) * t.gh * 4;
    if (overlay) {
        LOG_FIRST(4, "d3d12: CPU pixels drawn over target %08X", t.data);
        UploadColorTarget(t, d.width, d.height, uv, true, write, [&](temp_recomp::SurfaceMemoryView upload) {
            const auto pixels = LatchCpuChanges(t, guest_memory_);
            StageBgraRows(pixels, t.gw * 4, t.gw, t.gh, upload);
        });
    } else {
        std::vector<uint8_t> pixels;
        uint32_t pitch;
        DecodeLevel(d, 0, 0, guest_memory_.Map(d.data), nullptr, pixels, pitch);
        UploadColorRows(t, d.width, d.height, uv, write, pixels, pitch);
    }
}

// The fullscreen table belongs to the current heap and has fixed descriptors.
uint32_t D3D12Backend::EnsureBlitSamplers() {
    if (blit_sampler_slot_) return *blit_sampler_slot_;
    const uint32_t slot = AllocSamplerTable();
    temp_recomp::WriteD3D12FullscreenSamplers(*dev_.Get(), sampler_pages_.Cpu(slot), sampler_pages_.Increment());
    blit_sampler_slot_ = slot;
    return slot;
}

// the full screen triangle: cb at b0 and b1, views at srv_slot; without a sampler slot EnsureBlitSamplers gives it
void D3D12Backend::DrawFullScreen(ID3D12PipelineState* pso, D3D12_GPU_VIRTUAL_ADDRESS cb, uint32_t srv_slot,
                                  std::optional<uint32_t> sampler_slot) {
    temp_recomp::RecordD3D12FullscreenTriangle(*List(), draw_bindings_, pso, cb, [&] {
        const uint32_t sampler = sampler_slot ? *sampler_slot : EnsureBlitSamplers();
        return temp_recomp::D3D12FullscreenTables{srv_addresses_.Gpu(srv_slot), sampler_pages_.Gpu(sampler)};
    });
    if (measure_frame_owners_) ++fullscreen_draws_;
}

D3D12Backend::PreparedBlit D3D12Backend::PrepareBlit(const float uv[4], const BlitOptions& o) {
    using Pass = temp_recomp::D3D12FullscreenPass;
    auto* pipeline = EnsureFullscreenPipeline(o.over ? Pass::BlitPremultiplied : Pass::Blit, o.rtv);
    if (!pipeline) return {};
    const uint32_t slot = AllocSrvSlots(2);
    const uint32_t samplers = EnsureBlitSamplers();
    const Alloc constants = Upload(256, 256);
    const auto payload = temp_recomp::D3D12BlitConstants(uv, o.gamma, o.alpha, o.taps, o.mul);
    std::memcpy(constants.cpu, payload.data(), payload.size() * sizeof(float));
    return {pipeline, constants.gpu, slot, samplers};
}

void D3D12Backend::RecordBlit(ID3D12Resource* src, DXGI_FORMAT fmt, const PreparedBlit& blit) {
    if (!blit.pipeline) throw std::runtime_error("Could not prepare native blit pipeline");
    temp_recomp::WriteD3D12FullscreenTexture(*dev_.Get(), src, fmt, srv_addresses_.Cpu(blit.views));
    temp_recomp::WriteD3D12FullscreenTexture(*dev_.Get(), gamma_ramp_.Lookup(), kBgra,
                                            srv_addresses_.Cpu(blit.views + 1));
    DrawFullScreen(blit.pipeline, blit.constants, blit.views, blit.samplers);
}

void D3D12Backend::Blit(ID3D12Resource* src, DXGI_FORMAT fmt, const float uv[4], const BlitOptions& options) {
    RecordBlit(src, fmt, PrepareBlit(uv, options));
}

// Reference remains available; unknown/unset values retain original signatures.
static bool CanonicalVertexInputs() {
    static const bool enabled = [] {
        const char* value = std::getenv("TEMP_RECOMP_CANONICAL_VERTEX_INPUTS");
        return value && value[0] == '1' && !value[1];
    }();
    return enabled;
}

bool D3D12Backend::QueuedDrawPreparationEnabled() const noexcept {
    return QueuedVertexShaderGeneration() != 0;
}

temp_recomp::D3DShaderPrepareQueue* D3D12Backend::StartShaderPreparation() {
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    // This worker produces DXBC. DXIL requests use the render-owned session
    // and cache until they have their own preparation queue.
    if (!dxc_path_.empty()) return nullptr;
#endif
    std::call_once(shader_prepare_once_,[this] {
        std::lock_guard lifecycle(shader_prepare_lifecycle_);
        if(shader_prepare_stopped_.load(std::memory_order_acquire))return;
        const auto idle_timeout = QueuedDrawPreparationEnabled() ? std::chrono::milliseconds{500}
                                                                 : std::chrono::milliseconds::zero();
        shader_prepare_=std::make_unique<temp_recomp::D3DShaderPrepareQueue>([](const std::string&source,const std::string&entry,const std::string&profile) {
            thread_local bool named=false;if(!named){SetThreadDescription(GetCurrentThread(),L"native shader preparation");named=true;}
            TEMP_XBE_ZONE("Native shader background compile");
            return temp_recomp::CompileDeferredD3DShader(source, entry, profile);
        }, idle_timeout);
        shader_prepare_ready_.store(shader_prepare_.get(),std::memory_order_release);
        LOGR("native shader preparation: %s, 16 jobs, source limit 256 KiB, retained bytecode/diagnostics 512 KiB; original compile fallback",
             idle_timeout.count() ? "1 lazy CPU worker with 500 ms idle timeout" : "2 CPU workers");
    });
    return shader_prepare_ready_.load(std::memory_order_acquire);
}

void D3D12Backend::PrepareVertexShader(const VertexShader& shader) {
    if (!LegacyShaderPreparationEnabled() || ext_ || g_shader_hooks || !shader.native_program ||
        !shader.native_layout || shader_prepare_stopped_.load(std::memory_order_acquire)) return;
    uint16_t regs=0;uint64_t decode=0;
    if(!ShaderInputHint(*shader.native_layout,regs,decode))return;
    // No guessed quad variant. A real draw with different bound inputs/quad
    // semantics takes the exact synchronous path, never a substitute shader.
    TEMP_XBE_ZONE("Native shader preparation hint");
    if(auto* prepare=StartShaderPreparation()){
        const auto*layout=shader.native_program->ConstantLayout();
        prepare->Offer(layout&&layout->Packed()?PackedVertexProgramHlsl(*shader.native_program,*layout,regs,decode,CanonicalVertexInputs()):
            (CanonicalVertexInputs()?CanonicalVertexProgramHlsl(*shader.native_program,regs,decode):VertexProgramHlsl(*shader.native_program,regs,decode)),"main","vs_5_0");
    }
}

temp_recomp::ConstantReadPrefix ReflectNativeDrawConstantReads(const temp_recomp::DxbcReflection& reflection){
    constexpr auto offset = offsetof(DrawConstants, pc);
    constexpr auto bytes = sizeof(DrawConstants::pc);
    temp_recomp::ConstantReadPrefix prefix{sizeof(DrawConstants), false};
    for (const uint32_t layout : kDrawConstantsLayouts)
        if ((prefix = temp_recomp::ReflectConstantReadPrefix(reflection, 1, layout, offset, bytes)).known) break;
    return prefix;
}

#if TEMP_RECOMP_BUILD_DXC_SHADERS
bool D3D12Backend::ConfigureDxil() {
    const wchar_t* path = _wgetenv(L"TEMP_RECOMP_DXC_SHADER_DLL");
    if (!path || !*path) return true;
    const std::filesystem::path requested(path);
    D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_0};
    if (FAILED(dev_->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) ||
        model.HighestShaderModel < D3D_SHADER_MODEL_6_0) {
        LOGE("d3d12: DXIL shader mode requires Shader Model 6.0");
        return false;
    }
    const DWORD attributes = requested.is_absolute() ? GetFileAttributesW(requested.c_str()) : INVALID_FILE_ATTRIBUTES;
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        LOGE("d3d12: DXIL shader compiler unavailable at the requested absolute DLL path");
        return false;
    }
    dxc_path_ = requested;
    const wchar_t* cache_directory = _wgetenv(L"TEMP_RECOMP_SHADER_CACHE_DIR");
    if (cache_directory && *cache_directory)
        dxc_identity_valid_ = temp_d3d_shader_cache_dxc_identity(dxc_path_.c_str(), &dxc_identity_) != 0;
    return true;
}

ID3DBlob* D3D12Backend::CompileDxil(const std::string& source, const char* entry,
                                    const char* profile, uint64_t& hash) {
    const bool vertex = std::strcmp(profile, "vs_5_0") == 0;
    const bool pixel = std::strcmp(profile, "ps_5_0") == 0;
    if (!vertex && !pixel && std::strcmp(profile, "gs_5_0") != 0) {
        LOGE("d3d12: DXIL graphics shader profile %s unsupported", profile);
        return nullptr;
    }
    const char* target = vertex ? "vs_6_0" : pixel ? "ps_6_0" : "gs_6_0";
    const wchar_t* wide_target = vertex ? L"vs_6_0" : pixel ? L"ps_6_0" : L"gs_6_0";
    const uint64_t profile_seed = Hash(target, std::strlen(target));
    hash = Hash(source.data(), source.size(), Hash(entry, std::strlen(entry), profile_seed));
    if (const auto* compiled = shader_bytecode_.FindCompiled(hash))
        return compiled->second.code.Get();

    TEMP_XBE_ZONE("SDK DXIL shader preparation");
    PerfScope perf_compile{g_perf.compile};
    const auto arithmetic = pixel ? temp_recomp::DxcShaderArithmetic::CompilerDefault
                                  : temp_recomp::DxcShaderArithmetic::Strict;
    constexpr auto pc_offset = offsetof(DrawConstants, pc);
    constexpr auto pc_bytes = sizeof(DrawConstants::pc);
    const uint32_t binding_layout[] = {
        sizeof(DrawConstants), kDrawConstantsBaseBytes, pc_offset, pc_bytes, sizeof(State::vsc),
        static_cast<uint32_t>(arithmetic)
    };
    TempDxilCacheHeader packet{};
    TempDxilCacheKey cache_key{};
    ComPtr<ID3DBlob> cached;
    if (dxc_identity_valid_)
        temp_d3d_shader_cache_lookup_dxil(source.data(),source.size(),entry,target,&dxc_identity_,
            binding_layout,static_cast<unsigned>(std::size(binding_layout)),&cache_key,&cached);
    const bool cache_hit = cached && temp_d3d_shader_cache_read_dxil(cached.Get(), &packet) &&
                           packet.constant_bytes <= sizeof(DrawConstants);
    temp_recomp::DxcShaderResult result;
    HRESULT status = S_OK;
    if (cache_hit) {
        ++g_perf.shader_disk_hits;
    } else {
        if (!dxc_session_) {
            status = temp_recomp::DxcShaderCompiler::Open(dxc_path_, dxc_session_);
            if (SUCCEEDED(status) && dxc_identity_valid_) {
                TempDxilCacheIdentity loaded{};
                dxc_identity_valid_ = temp_d3d_shader_cache_dxc_identity(dxc_path_.c_str(), &loaded) &&
                    std::memcmp(loaded.digest, dxc_identity_.digest, sizeof(loaded.digest)) == 0;
                cache_key.valid &= dxc_identity_valid_;
            }
        }
        if (SUCCEEDED(status)) {
            const std::string_view name(entry);
            status = dxc_session_->Compile(source, std::wstring(name.begin(), name.end()),
                                          wide_target, result, arithmetic);
            ++g_perf.shaders;
        }
        if (SUCCEEDED(status)) {
            temp_recomp::ConstantReadPrefix dc{sizeof(DrawConstants), false};
            for (const uint32_t layout : kDrawConstantsLayouts)
                if ((dc = result.metadata.ConstantReads(1, layout, pc_offset, pc_bytes)).known) break;
            const auto vc = result.metadata.ConstantReads(0, sizeof(State::vsc));
            packet.constant_bytes = dc.bytes;
            if (dc.known) packet.flags |= TEMP_DXIL_DRAW_CONSTANTS_KNOWN;
            if (dc.reads_selected_range) packet.flags |= TEMP_DXIL_READS_PIXEL_CONSTANTS;
            if (!vc.known || vc.bytes) packet.flags |= TEMP_DXIL_VERTEX_CONSTANTS;
            if (result.metadata.HasStableStripInputs()) packet.flags |= TEMP_DXIL_STRIP_STABLE;
            if (result.metadata.UsesTextureTables(vertex)) packet.flags |= TEMP_DXIL_TEXTURE_TABLES;
        }
    }
    const auto* bytes = cache_hit ? static_cast<const uint8_t*>(cached->GetBufferPointer()) + sizeof(packet)
                                  : result.bytecode.data();
    const size_t size = cache_hit ? packet.size : result.bytecode.size();
    CompiledShader compiled;
    if (SUCCEEDED(status) && size) status = D3DCreateBlob(size, &compiled.code);
    if (!compiled.code) {
        LOGE("d3d12: %s DXIL preparation failed (0x%08lX): %s", target,
            static_cast<unsigned long>(FAILED(status) ? status : E_FAIL), result.diagnostics.c_str());
        return nullptr;
    }
    std::memcpy(compiled.code->GetBufferPointer(), bytes, size);
    compiled.stable_strip_inputs = (packet.flags & TEMP_DXIL_STRIP_STABLE) != 0;
    compiled.texture_tables = (packet.flags & TEMP_DXIL_TEXTURE_TABLES) != 0;
    compiled.dc_reads = {packet.constant_bytes, (packet.flags & TEMP_DXIL_DRAW_CONSTANTS_KNOWN) != 0,
                         (packet.flags & TEMP_DXIL_READS_PIXEL_CONSTANTS) != 0};
    compiled.vertex_constants = (packet.flags & TEMP_DXIL_VERTEX_CONSTANTS) != 0;
    if (!cache_hit && cache_key.valid && result.diagnostics.empty() && size <= 256 * 1024 - sizeof(packet)) {
        ComPtr<ID3DBlob> record;
        if (SUCCEEDED(D3DCreateBlob(sizeof(packet) + size, &record))) {
            std::memcpy(packet.magic, "TRDXIL01", sizeof(packet.magic));
            packet.size = static_cast<uint32_t>(size);
            auto* destination = static_cast<uint8_t*>(record->GetBufferPointer());
            std::memcpy(destination, &packet, sizeof(packet));
            std::memcpy(destination + sizeof(packet), bytes, size);
            temp_d3d_shader_cache_publish_dxil(&cache_key,record.Get());
        }
    }
    return shader_bytecode_.AddCompiled(hash, std::move(compiled)).code.Get();
}
#endif

ID3DBlob* D3D12Backend::Compile(const std::string& src, const char* entry, const char* profile, uint64_t& hash) {
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    if (!dxc_path_.empty()) return CompileDxil(src, entry, profile, hash);
#endif
    // one source can hold several entry points
    uint64_t profile_seed = Hash(profile, std::strlen(profile));
    uint64_t entry_seed = Hash(entry, std::strlen(entry), profile_seed);
    hash = Hash(src.data(), src.size(), entry_seed);
    if (const auto* compiled = shader_bytecode_.FindCompiled(hash))
        return compiled->second.code.Get();
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> err;
    TEMP_XBE_ZONE("Native shader bytecode prepare");
    PerfScope perf_compile{g_perf.compile};
    int compiled = 0;
    HRESULT hr=temp_recomp::PrepareD3DShader(shader_prepare_ready_.load(std::memory_order_acquire),src,entry,profile,&code,&err,&compiled,
        [](temp_recomp::D3DShaderPrepareQueue*queue,const std::string&source,const char*entry,const char*profile,temp_recomp::D3DShaderPrepareResult&out){
            TEMP_XBE_ZONE("Native shader background wait");return queue->Take(source,entry,profile,out);
        }, QueuedVertexShaderGeneration() != 0, temp_d3d_shader_compile_cached_background,
        temp_d3d_shader_cache_publish_prepared_background);
    if (compiled && QueuedVertexShaderGeneration()) {
        vertex_shader_generation_.fetch_add(1, std::memory_order_relaxed);
        if (SUCCEEDED(hr) && code && std::strncmp(profile, "vs_", 3) == 0 && QueuedDrawPreparationEnabled())
            cold_vertex_shader_seen_.store(true, std::memory_order_relaxed);
    }
    g_perf.shaders += compiled;
    g_perf.shader_disk_hits += !compiled && SUCCEEDED(hr);
    if (hr == E_OUTOFMEMORY) {
        // No bytecode or negative entry is published for a transient failure.
        static std::atomic<unsigned> reported{0};
        if (reported.fetch_add(1, std::memory_order_relaxed) < 16)
            LOGE("d3d12: %s shader bytecode allocation ran out of memory", profile);
        return nullptr;
    }
    if (FAILED(hr)) {
        LOGE("d3d12: %s compile failed: %s", profile, err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
        LOGE("%s", src.c_str());
        shader_bytecode_.GetOrAddCompiled(hash).code.Reset();
        return nullptr;
    }
    auto& stored = shader_bytecode_.GetOrAddCompiled(hash);
    stored.code = code;
    {
        const temp_recomp::DxbcReflection reflection(code->GetBufferPointer(), code->GetBufferSize());
        stored.texture_tables = temp_recomp::UsesNativeTextureTables(reflection, !std::strcmp(profile, "vs_5_0"));
        stored.dc_reads = ReflectNativeDrawConstantReads(reflection);
        const auto reads = temp_recomp::ReflectConstantReadPrefix(reflection, 0, sizeof(State::vsc));
        stored.vertex_constants = !reads.known || reads.bytes != 0;
    }
    return code.Get();
}

// a full screen pass's pipeline: solid, no culling, one target, writing all channels; callers set the blend
D3D12_GRAPHICS_PIPELINE_STATE_DESC D3D12Backend::FullScreenPipelineDesc(ID3DBlob* vs, ID3DBlob* ps,
                                                                        DXGI_FORMAT rtv) const {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = root_.Get();
    d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = rtv;
    d.SampleDesc.Count = 1;
    return d;
}

ID3D12PipelineState* D3D12Backend::EnsureFullscreenPipeline(
    temp_recomp::D3D12FullscreenPass pass, DXGI_FORMAT format) {
    temp_recomp::D3D12FullscreenBytecode bytecode{};
#if __has_include("linear-present-vs.generated.h") && __has_include("linear-present-ps.generated.h")
    if (pass == temp_recomp::D3D12FullscreenPass::BlitLinear) {
        bytecode = {{kLinearPresentVS, sizeof(kLinearPresentVS)},
                    {kLinearPresentPS, sizeof(kLinearPresentPS)}};
    }
#endif
#if __has_include("unscaled-present-vs.generated.h") && __has_include("unscaled-present-ps.generated.h")
    if (pass == temp_recomp::D3D12FullscreenPass::BlitUnscaled) {
        bytecode = {{kUnscaledPresentVS, sizeof(kUnscaledPresentVS)},
                    {kUnscaledPresentPS, sizeof(kUnscaledPresentPS)}};
    }
#endif
#if __has_include("fullscreen-blit-vs.generated.h") && __has_include("fullscreen-blit-ps.generated.h")
    using Pass = temp_recomp::D3D12FullscreenPass;
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    // The optional DXIL route keeps its selected compiler for these passes.
    const bool use_embedded_blit = dxc_path_.empty();
#else
    constexpr bool use_embedded_blit = true;
#endif
    if (use_embedded_blit && (pass == Pass::Blit || pass == Pass::BlitPremultiplied)) {
        bytecode = {{kFullscreenBlitVS, sizeof(kFullscreenBlitVS)},
                    {kFullscreenBlitPS, sizeof(kFullscreenBlitPS)}};
    }
#endif
    return fullscreen_pipelines_.Get(pass, format, *dev_.Get(), *root_.Get(),
        [this](const std::string& source, const char* entry, const char* profile) {
            uint64_t hash;
            auto* code = Compile(source, entry, profile, hash);
            return code ? D3D12_SHADER_BYTECODE{code->GetBufferPointer(), code->GetBufferSize()}
                        : D3D12_SHADER_BYTECODE{};
        }, bytecode);
}

// Pass's pipeline for the shader, kept in blit_psos_; null when it can't be made
ID3D12PipelineState* D3D12Backend::EnsurePassPipeline(const char* hlsl, const char* entry, DXGI_FORMAT rtv,
                                                      float blend) {
    uint64_t seed = uint64_t(rtv) << 1 | (blend >= 0 ? 1 : 0);
    uint64_t source_seed = Hash(hlsl, std::strlen(hlsl), seed);
    auto& pso = blit_psos_[Hash(entry, std::strlen(entry), source_seed)];
    if (pso) return pso.Get();
    uint64_t h;
    ID3DBlob* vs = Compile(hlsl, "vs", "vs_5_0", h);
    ID3DBlob* ps = Compile(hlsl, entry, "ps_5_0", h);
    if (!vs || !ps) return nullptr;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = FullScreenPipelineDesc(vs, ps, rtv);
    if (blend >= 0) {
        auto& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE;
        b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_BLEND_FACTOR;
        b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_INV_BLEND_FACTOR;
        b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    }
    if (FAILED(dev_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso)))) return nullptr;
    return pso.Get();
}

void D3D12Backend::Pass(const char* hlsl, const char* entry, DXGI_FORMAT rtv, D3D12_CPU_DESCRIPTOR_HANDLE rh,
                        uint32_t w, uint32_t h, ID3D12Resource* const src[3], const DXGI_FORMAT fmt[3],
                        const float p[8], float blend) {
    feedback_region_.Reset();
    ID3D12PipelineState* pso = EnsurePassPipeline(hlsl, entry, rtv, blend);
    if (!pso) return;
    uint32_t slot = AllocSrvSlots(4);
    for (int i = 0; i < 4; i++) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = i < 3 && src[i] ? fmt[i] : kBgra;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        dev_->CreateShaderResourceView(i < 3 ? src[i] : nullptr, &sv, srv_addresses_.Cpu(slot + i));
    }
    Alloc cb = Upload(256, 256);
    std::memcpy(cb.cpu, p, 8 * sizeof(float));
    OrderedList()->OMSetRenderTargets(1, &rh, FALSE, nullptr);
    SetFullViewport(w, h);
    if (blend >= 0) {
        float f[4] = {blend, blend, blend, blend};
        draw_bindings_.Blend(cl_.Get(), f);
    }
    DrawFullScreen(pso, cb.gpu, slot);
    bound_rt_ = bound_ds_ = nullptr;
}

void D3D12Backend::RecordFeedbackDraw(const State& s, const DrawShaders& sh, const Assembled& a,
                                      GuestExtent size, const temp_recomp::ScissorCoverage& clip,
                                      bool immutable_cpu_shape) {
    auto* target = bound_rt_;
    if (!target || !feedback_region_.Tracks(target->res.Get())) return;
    if (!clip.count) return;
    auto* source = target->res.Get();
    if (!immutable_cpu_shape || ext_ || g_shader_hooks || cap_ || !sh.prog || sh.quad ||
        a.pretransformed || a.native_fetch || a.topology != Topology::Triangles ||
        !HasNativeVertexProgram(s) || size.dx != 0 || !std::isfinite(s.zscale) || s.zscale < 1.0f ||
        (a.index_count ? (!a.index_src || a.index_count > 768 ||
             !temp_recomp::NativeVertexIndicesWithinBounds(a.index_src, a.index_count, a.index16,
                                                        a.base_vertex, a.vertex_count))
                       : a.draw_count > a.vertex_count)) {
        feedback_region_.Dirty(source);
        return;
    }

    const auto& program = s.vs->native_program;
    if (feedback_vertex_program_.get() != program.get()) {
        feedback_vertex_projection_ = RecognizeFeedbackVertexProjection(*program);
        feedback_vertex_program_ = program;
    }
    if (!feedback_vertex_projection_) return feedback_region_.Dirty(source);
    const auto& projection = *feedback_vertex_projection_;
    if (!(a.regs & (1u << projection.input)) || (a.decode >> (4 * projection.input) & 15))
        return feedback_region_.Dirty(source);
    const auto& element = a.elements[projection.input];
    if (element.buffer >= a.buffer_count || element.buffer >= a.buffers.size())
        return feedback_region_.Dirty(source);
    const auto& buffer = a.buffers[element.buffer];
    const unsigned channels = element.format == DXGI_FORMAT_R32G32B32_FLOAT ? 3 :
        element.format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 4 : 0;
    D3D12_BOX bounds;
    if (!buffer.src || !temp_recomp::ProjectD3D12FeedbackRegion(
            {std::as_bytes(std::span(buffer.src, buffer.bytes)), a.vertex_count, buffer.stride,
             element.offset, channels}, s.vsc,
            projection, {size.w, size.h, target->w, target->h}, bounds))
        return feedback_region_.Dirty(source);
    feedback_region_.Wrote(source, bounds, target->w, target->h);
}

// a copy of the target to read while drawing to it
ID3D12Resource* D3D12Backend::Feedback(Target& t) {
    if (!t.fb) {
        const auto result = temp_recomp::CreateD3D12FeedbackCopy(*dev_.Get(), *t.res.Get(), t.fb, t.fb_state);
        if (FAILED(result)) {
            if (!ext_) {
                CheckD3D12Init(result, "render-target feedback texture");
                throw std::runtime_error("Native render-target feedback texture unavailable");
            }
            return nullptr;
        }
    }
    const bool track = !t.depth && t.fmt == kBgra &&
        (&t == bound_rt_) && !ext_ && !g_shader_hooks && !cap_;
    const auto* pending = track ? feedback_region_.Pending(t.res.Get(), t.fb.Get()) : nullptr;
    if (pending && !pending->right && t.fb_state == D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
        return t.fb.Get();
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_COPY_DEST);
    if (pending && pending->right) {
        const D3D12_TEXTURE_COPY_LOCATION from{t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        const D3D12_TEXTURE_COPY_LOCATION to{t.fb.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        List()->CopyTextureRegion(&to, pending->left, pending->top, 0, &from, pending);
    } else {
        List()->CopyResource(t.fb.Get(), t.res.Get());
    }
    Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (track) feedback_region_.Refreshed(t.res.Get(), t.fb.Get());
    else feedback_region_.Dirty(t.res.Get());
    return t.fb.Get();
}

// The depth buffer whose memory a linear 32-bit colour texture reads, null when
// the texture has another layout or the memory has other contents.
Target* D3D12Backend::DepthBytesTarget(const ImageView& view) {
    const auto& d = view.description;
    const auto format = uint32_t(view.layout_token);
    if (!view.reader || d.shadow || d.levels != 1 || d.format != ImageFormat::Bgra8 || !(d.flags & ImageRectCoordinates) ||
        !(format == 0x12 || format == 0x1e || (format >= 0x3f && format <= 0x41)) ||
        uint32_t(view.layout_token >> 32) != GuestPitch(d.width)) return nullptr;
    const auto at = targets_.find(SizedTargetKey(view.identity, true, d.width, d.height));
    if (at == targets_.end()) return nullptr;
    Target& t = at->second;
    if (t.gw != d.width || t.gh != d.height || t.depth_bits != 24 ||
        temp_recomp::StencilSample(t.depth_storage) == DXGI_FORMAT_UNKNOWN ||
        TargetBackingReclaimed(t) || TargetStale(t.data)) return nullptr;
    return &t;
}

// t's depth and stencil as the console stores them, red the lowest byte
ID3D12Resource* D3D12Backend::DepthBytes(Target& t) {
    using Pass = temp_recomp::D3D12FullscreenPass;
    constexpr auto format = DXGI_FORMAT_R8G8B8A8_UNORM;
    const bool f24 = t.depth_storage == DXGI_FORMAT_R32G8X24_TYPELESS;
    auto* pipeline = EnsureFullscreenPipeline(f24 ? Pass::DepthF24Bytes : Pass::DepthBytes, format);
    if (!pipeline) throw std::runtime_error("Depth byte pipeline unavailable");
    if (!depth_bytes_view_ && FAILED(CreateHeap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, false, depth_bytes_view_)))
        throw std::runtime_error("Depth byte view unavailable");
    if (!t.fb) {
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        auto desc = Texture2DDesc(format, t.w, t.h);
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&t.fb))))
            throw std::runtime_error("Depth byte texture unavailable");
        t.fb_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }
    if (cap_) fprintf(cap_, "%04u depth bytes %08X\n", cap_i_++, t.data);
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    // Recording a target binding reads its descriptor at once.
    const auto target = depth_bytes_view_->GetCPUDescriptorHandleForHeapStart();
    dev_->CreateRenderTargetView(t.fb.Get(), nullptr, target);
    SetBlitTarget(target, t.w, t.h);
    const uint32_t slot = AllocSrvSlots(2);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DepthSample(t.depth_storage);
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    dev_->CreateShaderResourceView(t.res.Get(), &view, srv_addresses_.Cpu(slot));
    view.Format = temp_recomp::StencilSample(t.depth_storage);
    view.Texture2D.PlaneSlice = 1;
    dev_->CreateShaderResourceView(t.res.Get(), &view, srv_addresses_.Cpu(slot + 1));
    DrawFullScreen(pipeline, Upload(256, 256).gpu, slot);
    Transition(t.fb.Get(), t.fb_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return t.fb.Get();
}

static D3D12_SHADER_BYTECODE DrawShaderBytecode(ID3DBlob& blob) {
    return {blob.GetBufferPointer(), blob.GetBufferSize()};
}

static void TraceDrawPipelineCreation(const PsoKey& key, uint64_t presents, HRESULT status,
                                      PerfClock::duration elapsed, D3D12_SHADER_BYTECODE vertex,
                                      D3D12_SHADER_BYTECODE pixel, D3D12_SHADER_BYTECODE geometry) {
    constexpr char digits[] = "0123456789abcdef";
    const auto bytes = std::as_bytes(std::span(&key, 1));
    char encoded[2 * sizeof(key) + 1];
    for (size_t i = 0; i < bytes.size(); ++i) {
        const auto value = std::to_integer<unsigned>(bytes[i]);
        encoded[2 * i] = digits[value >> 4];
        encoded[2 * i + 1] = digits[value & 15];
    }
    encoded[2 * sizeof(key)] = '\0';
    const auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed);
    const auto digest = [](D3D12_SHADER_BYTECODE shader) {
        return static_cast<unsigned long long>(
            shader.BytecodeLength ? XXH3_64bits(shader.pShaderBytecode, shader.BytecodeLength) : 0);
    };
    LOGR("native draw pipeline key: present %llu status %08x create_ns %llu key %s bytecode %016llx %016llx %016llx",
         static_cast<unsigned long long>(presents), static_cast<unsigned>(status),
         static_cast<unsigned long long>(duration.count()), encoded,
         digest(vertex), digest(pixel), digest(geometry));
}

ID3D12PipelineState* D3D12Backend::EnsurePipeline(const PsoKey& k, ID3DBlob* vs, ID3DBlob* ps) {
    return psos_.FindOrCreate(k,
        [](const PsoKey& key) { return XXH3_64bits(&key, sizeof(key)); },
        [&]() -> temp_recomp::D3D12PipelineCreation {
            TEMP_XBE_ZONE("Native graphics pipeline create");
            D3D12_SHADER_BYTECODE line_geometry{};
            if(k.scaled_line){
                auto source = ScaledLineHlsl();
                if (k.zen && k.dsv_format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
                    temp_recomp::AddF24DepthVarying(source);
                uint64_t hash;auto*gs=Compile(source,"main","gs_5_0",hash);
                if (!gs) return {};
                line_geometry = DrawShaderBytecode(*gs);
            }
            g_perf.psos++;
            static const bool trace_keys = [] {
                const auto* value = std::getenv("TEMP_RECOMP_TRACE_DRAW_PIPELINE_KEYS");
                return value && std::strcmp(value, "1") == 0;
            }();
            const auto vertex = DrawShaderBytecode(*vs);
            const auto pixel = DrawShaderBytecode(*ps);
            const auto start = trace_keys ? PerfClock::now() : PerfClock::time_point{};
            auto created = temp_recomp::CreateD3D12DrawPipeline(*dev_.Get(), k, root_.Get(),
                vertex, pixel, line_geometry);
            if (trace_keys)
                TraceDrawPipelineCreation(k, presents_, created.status, PerfClock::now() - start,
                                          vertex, pixel, line_geometry);
            if (created.status == E_OUTOFMEMORY) {
                // Leave the key absent so a later draw can retry the allocation.
                static std::atomic<unsigned> reported{0};
                if (reported.fetch_add(1, std::memory_order_relaxed) < 16)
                    LOGE("d3d12: graphics pipeline allocation ran out of memory");
                return created;
            }
            if (FAILED(created.status)) LOGE("d3d12: pipeline creation failed");
            return created;
        },
        [&] { last_stream_prefixes_.Invalidate(); });
}

TexKind TextureKind(const TextureDesc& d) {
    if (d.cube) return kTexCube;
    if (d.depth > 1) return kTex3D;
    return kTex2D;
}

constexpr float kUpscaledMin = 1.01f;  // host texels per console texel past rounding: the target is upscaled

ID3D12Resource* D3D12Backend::BindTargetTexture(const State& s, int stage, const TextureDesc& d, Target& t, bool box,
                                                DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.sv[stage];
    if (&t == draw_ds_) {
        LOG_FIRST(8, "d3d12: stage %d samples the depth buffer %08X it draws with, the stage reads nothing", stage, t.data);
        return nullptr;
    }
    if (t.depth && (t.depth_storage == DXGI_FORMAT_R32G8X24_TYPELESS) != (ShadowDepthKind(d.format) == kF24ShadowDepth))
        throw std::logic_error("Depth image alias has an incompatible F24 representation");
    bool feedback = &t == draw_rt_;
    stages.rt[stage] = true;
    stages.target_extent[stage]={t.gw,t.gh};
    if (!t.depth) {
        Surface su;
        su.header = s.textures[size_t(stage)];
        UploadCpuTargetWrites(t, su);
    }
    info.kind = kTex2D;
    // a pass shrinking it averages each tap over a console texel, else upscaled taps skip texels and ghost
    Target* rt = FindTarget(s.rt, false);
    float k = float(t.w) / (t.gw * stages.k[stage]);
    if (!t.depth && box && k > kUpscaledMin && rt && rt != &t && (t.gw > rt->gw || t.gh > rt->gh)) {
        stages.wide[stage] = k;
        stages.shrink[stage] = &t;
        info.flags |= kTexWide;
    }
    if (ext_) ext_->Sampled(d, &t, 0, info);
    sv.Format = t.depth ? DepthSample(t.depth_storage) : t.fmt;
    if (!t.depth && OpaqueColorFormat(d.format))  // no-alpha format over a target reads alpha as one
        sv.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 1, 2,
            D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
    // the console reads the pixels it is about to overwrite: give the draw a copy
    stages.sources[stage]=feedback?&t.feedback_srv_source:&t.srv_source;
    if (feedback) return Feedback(t);
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (t.depth) {
        info.shadow = ShadowDepthKind(d.format);
        if (info.shadow == kF24ShadowDepth) stages.f24_x_padding[stage] = t.dx;
    }
    info.kind = kTex2D;
    return t.res.Get();
}

bool SameTexture(const Tex& tx, const TextureDesc& d) {
    return tx.res && !tx.upload_failed && !tx.native && tx.d.format == d.format && tx.d.width == d.width && tx.d.height == d.height &&
           tx.d.depth == d.depth && tx.d.levels == d.levels && tx.d.cube == d.cube && tx.d.pitch == d.pitch;
}

// Preserve the bound version until its replacement has actually been allocated.
HRESULT D3D12Backend::CreateTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi) {
    g_perf.newtex++;
    Tex next{};
    next.d = d;
    next.fmt = HostFormat(HostStorage(d, fi));
    const auto storage = temp_recomp::DescribeD3D12SampledTexture(next.fmt, d.width, d.height,
        d.depth, d.levels, d.cube, fi.compressed && HostStorage(d, fi) == fi.host);
    next.levels = storage.levels;
    const HRESULT status = TrySmallSampledTexture(storage.resource, next.res) ? S_OK :
        temp_recomp::CreateD3D12CommittedSampledTexture(*dev_.Get(), storage.resource, next.res);
    if (FAILED(status)) return status;
    if (!next.res) return E_UNEXPECTED;
    if (tx.res) CurrentFrame().garbage.push_back(tx.res);
    tx = std::move(next);
    return S_OK;
}


#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
uint32_t ConsumedTextureResource(ID3D12Resource*resource)noexcept{
 if(!temp_recomp::ObservingConsumerInput()||!resource)return 0;auto&scope=*temp_recomp::consumer_input_scope;if(auto id=scope.sink->KnownResource(resource))return id;
 const auto d=resource->GetDesc();ComPtr<ID3D12Device>device;if(FAILED(resource->GetDevice(IID_PPV_ARGS(&device)))){scope.sink->Finish(2);return 0;}
 D3D12_FEATURE_DATA_FORMAT_INFO format{d.Format};if(FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_INFO,&format,sizeof(format)))||!format.PlaneCount){scope.sink->Finish(2);return 0;}
 const auto allocation=device->GetResourceAllocationInfo(0,1,&d);const auto[id,fresh]=scope.sink->Resource(resource,allocation.SizeInBytes);
 if(fresh)try{temp_recomp::archive_detail::Writer w(64);w(uint32_t(2),uint32_t(d.Dimension),d.Width,d.Height,d.DepthOrArraySize,d.MipLevels,uint32_t(d.Format),d.SampleDesc.Count,d.SampleDesc.Quality,uint32_t(format.PlaneCount));scope.sink->Note(scope.ticket,5,{id,0,0,0},w.bytes);}catch(...){scope.sink->Finish(2);}return id;
}
#endif
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "input_snapshot.cpp.inc"
#endif
void D3D12Backend::UploadTextureLevel(Tex& tx, uint32_t f, uint32_t l,
                                     const temp_recomp::ImageRows& pixels,
                                     temp_recomp::D3D12TextureTransfer transfer) {
    const uint32_t sub = f * tx.levels + l;
    if (!transfer) {
        const auto desc = tx.res->GetDesc();
        transfer = temp_recomp::QueryTextureUpload2D(*dev_.Get(), desc, sub);
    }
    if (!transfer)
        throw std::runtime_error("Invalid native texture upload footprint");
    bool tight = unrestricted_texture_copies_ && !ext_ && !g_shader_hooks && !cap_ &&
        !native_recording_ && !draw_history_.Enabled() && !srv_history_;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    tight = tight && !temp_recomp::ObservingConsumerInput();
#endif
    const UINT alignment = tight ? transfer.TightenUpload() : D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    const Alloc a = Upload(transfer.bytes, alignment, true);
    if (!a.cpu || !a.res) throw std::runtime_error("Native texture upload has no staging memory");
    if (!temp_recomp::StageD3D12TextureUpload(transfer, {a.cpu, transfer.bytes}, pixels, group_texture_upload_writes_)) {
        if (a.res && a.res == shared_upload_.Resource()) shared_upload_.CancelTextureTail(a);
        else texture_upload_tail_.Cancel(a);
        throw std::invalid_argument("Native texture rows do not fit the upload footprint");
    }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (temp_recomp::ObservingConsumerInput()) {
        auto& scope = *temp_recomp::consumer_input_scope;
        const auto id = ConsumedTextureResource(tx.res.Get());
        const auto& footprint = transfer.placed.Footprint;
        scope.sink->TextureRows(scope.ticket, id, f, l, {a.cpu, transfer.bytes},
            footprint.RowPitch, transfer.rows, footprint.Depth, transfer.row_bytes,
            pixels.row_bytes, pixels.rows, pixels.slices);
    }
#endif
    transfer.RecordUpload(*List(), tx.res.Get(), sub, a.res, a.off);
}

void D3D12Backend::UploadTexture(Tex& tx, const TextureDesc& d, const FormatInfo& fi, const uint8_t* p,
                                 const uint32_t* colours, bool same) {
    D3D12_RESOURCE_STATES st = same ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST;
    Transition(tx.res.Get(), st, D3D12_RESOURCE_STATE_COPY_DEST);
    uint32_t faces = d.cube ? 6 : 1;
    std::vector<uint8_t> px;
    for (uint32_t f = 0; f < faces; f++) {
        for (uint32_t l = 0; l < tx.levels; l++) {
            temp_recomp::ImageRows pixels;
            if (!ext_ && BorrowTextureLevel(d, l, f, {p, TotalSize(d)}, pixels)) {
                ++g_perf.direct_tex_levels;
                g_perf.direct_tex_bytes += uint64_t(pixels.row_bytes) * pixels.rows * pixels.slices;
                UploadTextureLevel(tx, f, l, pixels);
            } else {
                uint32_t pitch;
                DecodeLevel(d, l, f, p, colours, px, pitch);
                if (ext_) ext_->Decoded(d, fi, f, l, px, pitch, tx.flags);
                uint32_t slices = std::max(d.depth >> l, 1u);
                UploadTextureLevel(tx, f, l, temp_recomp::PackedImageRows(px, pitch, slices));
            }
        }
    }
    Transition(tx.res.Get(), st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

void FillTextureView(const Tex& tx, const TextureDesc& d, D3D12_SHADER_RESOURCE_VIEW_DESC& sv) {
    if (!d.cube && d.depth <= 1) sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    temp_recomp::SetD3D12SampledTextureView(tx.fmt, tx.levels, d.cube, d.depth > 1, sv);
}

// a P8 texture's palette: its colours, their address (part of the texture's key) and their hash, all 0 without one
struct StagePalette {
    struct Uninitialized {};
    uint32_t colours[256];
    uint32_t va = 0;
    uint64_t hash = 0;
    bool present = false;
    const uint32_t* borrowed = nullptr;

    StagePalette() noexcept : colours{} {}
    // Native binds can have no palette at all. Every active copy fills the
    // whole table before it is handed to a texture decoder.
    explicit StagePalette(Uninitialized) noexcept {}

    const uint32_t* UploadColours() const noexcept {
        return present ? (borrowed ? borrowed : colours) : nullptr;
    }
};

// a P8 texture is decoded with the stage's palette: 256 colours, fewer by the size code in the top two bits
void ReadBoundPalette(const State& s, int stage, StagePalette& palette,
                      const temp_recomp::D3D12GuestMemory& guest) {
    constexpr uint32_t kPaletteCommon = 0;     // D3DPalette: Common, its top two bits the size code
    constexpr uint32_t kPaletteData = 4;       // D3DPalette: Data, physical address of the colours
    constexpr uint32_t kPaletteSizeShift = 30;
    palette.borrowed = nullptr;
    const auto& view = s.palette_views[size_t(stage)];
    if (view.colours) {
        if (!CopyPalette(view,palette.colours)) return;
        ++g_perf.native_palette_reads;
        palette.va = view.identity;
        palette.hash = Hash(palette.colours,sizeof(palette.colours));
        palette.present = true;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(temp_recomp::ObservingConsumerInput()){auto&scope=*temp_recomp::consumer_input_scope;scope.sink->Note(scope.ticket,8,{uint32_t(stage),palette.va,256,0},{reinterpret_cast<const uint8_t*>(palette.colours),sizeof(palette.colours)});}
#endif
        return;
    }
    if (!s.palettes[size_t(stage)]) return;
    uint32_t header = s.palettes[size_t(stage)];
    palette.va = guest.ResolvePhysical(guest.Read32(header + kPaletteData));
    uint32_t size_code = guest.Read32(header + kPaletteCommon) >> kPaletteSizeShift;
    size_t bytes = (std::size(palette.colours) >> size_code) * sizeof(uint32_t);
    std::memcpy(palette.colours, guest.Map(palette.va), bytes);
    std::memset(reinterpret_cast<uint8_t*>(palette.colours) + bytes, 0, sizeof(palette.colours) - bytes);
    palette.hash = Hash(palette.colours, sizeof(palette.colours));
    palette.present = palette.va != 0;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(palette.present&&temp_recomp::ObservingConsumerInput()){auto&scope=*temp_recomp::consumer_input_scope;scope.sink->Note(scope.ticket,8,{uint32_t(stage),palette.va,256,0},{reinterpret_cast<const uint8_t*>(palette.colours),sizeof(palette.colours)});}
#endif
}

void ReadStagePalette(const State& s,int stage,const TextureDesc& d,StagePalette& palette,
                      const temp_recomp::D3D12GuestMemory& guest){
    if(d.format==0x0b)ReadBoundPalette(s,stage,palette,guest);
}

DXGI_FORMAT NativeImageFormat(ImageFormat f) {
    switch(f){case ImageFormat::BC1:return DXGI_FORMAT_BC1_UNORM;case ImageFormat::BC2:return DXGI_FORMAT_BC2_UNORM;
    case ImageFormat::BC3:return DXGI_FORMAT_BC3_UNORM;case ImageFormat::R32Float:return DXGI_FORMAT_R32_FLOAT;
    case ImageFormat::R16Unorm:return DXGI_FORMAT_R16_UNORM;default:return DXGI_FORMAT_B8G8R8A8_UNORM;}
}
// Immutable indexed-image owners can supply the exact same padded palette hash.
// Borrowed/native API palettes and mismatched/expired hints keep the full reader.
std::atomic<uint64_t>g_immutable_palette_hash_hits{0};
void ReadImagePalette(const State&s,int stage,StagePalette&palette,const PaletteVersion*owner,
                      const temp_recomp::D3D12GuestMemory& guest){
    const bool enabled=ImmutablePaletteHashEnabled();
    const auto&view=s.palette_views[size_t(stage)];
    const auto known=owner?owner->View():PaletteView{};
    if(!enabled||!owner||known.colours!=view.colours||known.identity!=view.identity||known.count!=view.count){ReadBoundPalette(s,stage,palette,guest);return;}
    // The caller retains the immutable PaletteVersion through binding and
    // upload. Short tables still require an exact zero-padded copy.
    const auto* full = view.count == std::size(palette.colours) ? view.colours : nullptr;
    if (!full && !CopyPalette(view, palette.colours)) return;
    palette.borrowed = full;
    ++g_perf.native_palette_reads;g_immutable_palette_hash_hits.fetch_add(1,std::memory_order_relaxed);
    palette.va=view.identity;palette.hash=owner->ContentHash();palette.present=true;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(temp_recomp::ObservingConsumerInput()){auto&scope=*temp_recomp::consumer_input_scope;scope.sink->Note(scope.ticket,8,{uint32_t(stage),palette.va,256,0},{reinterpret_cast<const uint8_t*>(palette.UploadColours()),sizeof(palette.colours)});}
#endif
}
bool SameImage(const Tex& tx,const ImageView& v) {
    auto shape=v.description;shape.flags&=~uint8_t(ImageRectCoordinates);
    auto stored=tx.image;stored.flags&=~uint8_t(ImageRectCoordinates);
    return (tx.res || tx.encoded) && (!tx.upload_failed || tx.pending_upload != PendingImageUpload::None) && tx.native && stored==shape && tx.image_layout==(v.reader?v.layout_token:v.row_alignment) &&
        tx.image_reader==(v.reader?v.reader->LayoutIdentity():0);
}
bool D3D12Backend::AllowsPackedPalette(const State& s, int stage) const {
    if (!packed_palette_ready_ || sampler_source_ || ext_ || g_shader_hooks || cap_ ||
        native_recording_ || draw_history_.Enabled() || srv_history_) return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (temp_recomp::ObservingConsumerInput()) return false;
#endif
    const auto identity = s.images[size_t(stage)].identity;
    for (unsigned i = 0; i < s.images.size(); ++i) {
        if (i != unsigned(stage) && (!ImageBound(s.images[i]) || s.images[i].identity != identity)) continue;
        const auto& sampler = s.samplers[i];
        if (UsesSamplingBorder(sampler, sampler.address_u) || UsesSamplingBorder(sampler, sampler.address_v))
            return false;
    }
    return true;
}

static std::shared_ptr<const PaletteVersion> FullImagePalette(const ImageView& view, const uint32_t* colors) {
    if (!colors || !view.reader) return {};
    auto owner = view.reader->ResourcePalette();
    const auto palette = owner ? owner->View() : PaletteView{};
    if (palette.count != 256 || palette.colours != colors) return {};
    return owner;
}

bool HasDirectGuestImageBytes(const ImageView& view, const temp_recomp::D3D12GuestMemory& guest) {
    return view.resource && !view.bytes.empty() && guest.Matches(view.identity, view.bytes.data());
}

temp_recomp::SampledTextureBacking CaptureDirectTextureBacking(const ImageView& view,
                                                               const temp_recomp::D3D12GuestMemory& guest) {
    temp_recomp::SampledTextureBacking result;
    if ((view.description.flags & ImagePalette) || !HasDirectGuestImageBytes(view, guest)) return result;
    const auto physical = guest.PhysicalAddress(view.identity);
    if (!physical.can_reclaim) return result;
    if (result.Attach(physical.allocation_id, view.bytes.size(), guest.AllocationSize(physical.allocation_id))) {
        if (auto observe = temp_recomp::physical_allocation_observer.load(std::memory_order_acquire))
            result.SetGeneration(observe(view.identity, view.bytes.data(), view.bytes.size()));
    }
    return result;
}


bool D3D12Backend::AllowsArraySampling() const {
    if (ext_ || g_shader_hooks || cap_ || native_recording_ || draw_history_.Enabled() ||
        srv_history_ || UsesSourceStateTables()) return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (temp_recomp::ObservingConsumerInput()) return false;
#endif
    return true;
}

std::shared_ptr<NativeArraySlice> D3D12Backend::ReserveArraySlice(
    const D3D12_RESOURCE_DESC& desc, const ImageView& view, const uint32_t* palette) {
    if (!(view.description.flags & ImagePalette) || !view.reader ||
        !view.reader->WantsResource() || !FullImagePalette(view,palette) ||
        !AllowsArraySampling())
        return {};
    const auto* reader = dynamic_cast<const temp_recomp::GuestImageBacking*>(view.reader);
    const auto allocation = reader ? reader->AllocationLifetime() : nullptr;
    return texture_array_cohorts_.Reserve(*dev_.Get(), desc, allocation, texture_allocation_sizes_, [this] { return PrepareArrayDecoder(); });
}

bool D3D12Backend::PrepareArrayDecoder() {
    if (!array_decoder_attempted_) {
        array_decoder_attempted_ = true;
#if defined(TEMP_RECOMP_PREBUILT_ARRAY_DECODER)
        const auto mode = std::getenv("TEMP_RECOMP_GPU_MORTON");
        const auto shader = temp_recomp::GpuImageDecodeShader(mode) == temp_recomp::GpuImageDecodeHlsl
            ? D3D12_SHADER_BYTECODE{DecodeArrayFast,sizeof(DecodeArrayFast)}
            : D3D12_SHADER_BYTECODE{DecodeArrayReference,sizeof(DecodeArrayReference)};
        (void)array_decoder_.Initialize(dev_.Get(),nullptr,false,shader);
#endif
    }
    return array_decoder_.Ready();
}

bool D3D12Backend::CreateImage(Tex& tx, const ImageView& v, uint64_t key, const uint32_t* palette,
                               bool try_packed) {
    ++g_perf.newtex;
    // Earlier draws may still sample the old image after this binding changes.
    // Reserve its GPU reference before recording anything for the replacement.
    auto& retired = CurrentFrame().garbage;
    const bool replacing = bool(tx.res);
    if (replacing) retired.push_back(tx.res);

    Tex next{};
    next.native = true;
    next.image = v.description;
    next.image_layout = v.reader ? v.layout_token : v.row_alignment;
    next.image_reader = v.reader ? v.reader->LayoutIdentity() : 0;
    next.fmt = NativeImageFormat(v.description.format);
    const auto storage = temp_recomp::DescribeD3D12SampledTexture(next.fmt, v.description.width,
        v.description.height, v.description.depth, v.description.levels,
        v.description.flags & ImageCube, ImageCompressed(v.description.format));
    next.levels = storage.levels;
    const auto& td = storage.resource;
    const uint32_t w = uint32_t(td.Width), h = td.Height;

    const auto reuse_shape = temp_recomp::D3D12ReusableTextureShape::Describe(td);
    bool inspect_reuse = reuse_shape && !palette && !ext_ && !g_shader_hooks && !cap_ &&
        !native_recording_ && !draw_history_.Enabled() && !srv_history_ &&
        reclaimed_textures_.Contains(reuse_shape);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    inspect_reuse = inspect_reuse && !temp_recomp::ObservingConsumerInput();
#endif
    if (inspect_reuse) {
        next.guest_backing = CaptureDirectTextureBacking(v, guest_memory_);
        if (next.guest_backing.HasLiveGeneration()) {
            next.res = reclaimed_textures_.Take(reuse_shape, fence_->GetCompletedValue(), presents_ + 1);
            next.reused_sampled_state = bool(next.res);
        }
    }
    bool defer_residency = td.Width <= 512 && td.Height <= 512 &&
        !ext_ && !g_shader_hooks && !cap_ && !native_recording_ && !draw_history_.Enabled() && !srv_history_;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    defer_residency = defer_residency && !temp_recomp::ObservingConsumerInput();
#endif
    static const bool defer_compute_residency = [] {
        const char* value = std::getenv("TEMP_RECOMP_DEFER_COMPUTE_TEXTURE_RESIDENCY");
        return !value || std::strcmp(value, "0") != 0;
    }();
    using FirstWrite = temp_recomp::D3D12TextureResidency::FirstWrite;
    const auto allocate = [&](const D3D12_RESOURCE_DESC& desc, FirstWrite first_write = FirstWrite::Copy) {
        const bool compute = first_write == FirstWrite::Compute;
        // The native upload initializes every mip before sampling, so
        // ordinary BGRA uses the same bounded residency batch as BC textures.
        const bool defer_copy = !palette && (reuse_shape || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
        if (defer_residency && (compute ? defer_compute_residency : defer_copy) &&
            texture_residency_.TryCreate(*dev_.Get(), desc, next.res, first_write) == S_OK) {
            if (compute) {
                [[maybe_unused]] static const bool reported = [] {
                    LOGR("native compute texture residency: batched before submission");
                    return true;
                }();
            }
            return S_OK;
        }
        return temp_recomp::CreateD3D12CommittedSampledTexture(*dev_.Get(), desc, next.res);
    };
    HRESULT hr;
    if (CanDecodeImageOnGpu(v, palette)) {
        auto candidate = td;
        candidate.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        candidate.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const bool use_gpu = image_decode_allocation_.UseGpu(w, h, td.MipLevels, [&] {
            const auto [a, b] = texture_allocation_sizes_.QueryPair(
                *dev_.Get(), decode_allocation_device_.Get(), td, candidate);
            return temp_recomp::TextureDecodeAllocationCache::Decision{
                b.SizeInBytes != UINT64_MAX && b.SizeInBytes <= a.SizeInBytes,
                a.SizeInBytes != UINT64_MAX && b.SizeInBytes != UINT64_MAX};
        });
        if (use_gpu) {
            if (try_packed && palette && (v.description.flags & ImagePalette)) {
                const auto* encoded = dynamic_cast<const temp_recomp::EncodedImageReader*>(v.reader);
                const auto owner = FullImagePalette(v, palette);
                const auto layout = owner ? command_palettes_.Layout(owner->ContentHash(), owner, palette) :
                    temp_recomp::FindPaletteChannels({palette,256});
                bool same_palette = encoded && layout.has_value();
                for (unsigned level = 0; same_palette && level < next.levels; ++level) {
                    temp_recomp::GpuImageInput input;
                    same_palette = encoded->EncodedLevel(v,0,level,palette,input) &&
                        input.encoding == temp_recomp::GpuImageEncoding::Palette8 &&
                        input.palette.data() == palette && input.palette.size() == 256;
                }
                if (same_palette) {
                    const bool single = layout->stored == 1;
                    auto compact = candidate;
                    compact.Format = temp_recomp::D3D12DecodeTextureFormat(single ?
                        temp_recomp::D3D12ImageDecodeStorage::R : temp_recomp::D3D12ImageDecodeStorage::Rg);
                    const auto full_bytes = texture_allocation_sizes_.Query(*dev_.Get(), candidate).SizeInBytes;
                    const auto compact_bytes = texture_allocation_sizes_.Query(*dev_.Get(), compact).SizeInBytes;
                    // A small placed texture can save space even when both committed formats round to 64 KiB.
                    const bool can_place = compact_bytes == D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
                    const bool compact_created = full_bytes != UINT64_MAX &&
                        ((can_place && TrySmallSampledTexture(compact, next.res)) ||
                         (compact_bytes < full_bytes && SUCCEEDED(allocate(compact, FirstWrite::Compute))));
                    if (compact_created) {
                        next.packed_palette = *layout;
                        next.gpu_decoded = true;
                        next.fmt = single ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8_UNORM;
                    }
                }
            }
            if (!next.res) {
                next.encoded = StoreEncodedPalette(candidate, v, palette);
                if (next.encoded) {
                    next.fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
                    tx = std::move(next);
                    return true;
                }
            }
            if (!next.res && !replacing) {
                next.array_slice = ReserveArraySlice(candidate,v,palette);
                if (next.array_slice) {
                    next.res = &next.array_slice->ResourceForSlice();
                }
            }
            hr = next.res ? S_OK : allocate(candidate, FirstWrite::Compute);
            if (SUCCEEDED(hr)) {
                next.gpu_decoded = true;
                if (!next.packed_palette) next.fmt = DXGI_FORMAT_R8G8B8A8_UNORM;
            } else {
                // UAV storage is optional. Decode into the ordinary sampled
                // format through the same fallback used on unsupported devices.
                next.res.Reset();
                LOG_FIRST(4, "d3d12: native image %08X GPU decode allocation failed, hr %08lX; trying sampled texture",
                          v.identity, (unsigned long)hr);
            }
        }
    }
    if (!next.gpu_decoded)
        hr = next.res || TrySmallSampledTexture(td, next.res) ? S_OK : allocate(td);
    if (FAILED(hr)) {
        LOG_FIRST(8, "d3d12: native image %08X %ux%u format %u not made, hr %08lX",
                  v.identity, w, h, unsigned(v.description.format), (unsigned long)hr);
        if (replacing) retired.pop_back();
        else textures_.erase(key);
        return false;
    }
    if (!inspect_reuse) next.guest_backing = CaptureDirectTextureBacking(v, guest_memory_);
    tx = std::move(next);
    return true;
}

void FillImageView(DXGI_FORMAT format, uint32_t levels, const temp_recomp::PaletteChannels* packed_palette,
                   const ImageDescription& image, D3D12_SHADER_RESOURCE_VIEW_DESC& view);

bool D3D12Backend::PrepareSmallPalette(EncodedPalettePool& pool, const D3D12_RESOURCE_DESC& shape,
                                         uint64_t page_capacity) {
    if (!small_palette_preparing_) {
#if defined(TEMP_RECOMP_PREBUILT_PACKED_PALETTE_128)
        if (temp_recomp::GpuImageDecodeShader(std::getenv("TEMP_RECOMP_GPU_MORTON")) == temp_recomp::GpuImageDecodeHlsl)
            small_palette_preparing_ = small_palette_preparation_.Start(*dev_.Get(), shape, pool.layout,
                {PackedPalette128CS, sizeof(PackedPalette128CS)}, page_capacity, initial_decoded_slots_);
#endif
        pool.attempted = !small_palette_preparing_;
        return false;
    }

    auto outcome = small_palette_preparation_.TryTake();
    if (!outcome.finished) return false;
    pool.attempted = true;
    if (!outcome.resources) return false;
    auto& resources = *outcome.resources;
    if (!pool.slots.InitializePrefix(std::span(resources.slots).first(initial_decoded_slots_))) return false;
    pool.decoded_shape = shape;
    pool.chain.emplace(std::move(resources.chain));
    pool.page = std::move(resources.page);
    pool.ready = true;
    LOGR("native compact palette 128: prepared owners published");
    return true;
}

bool D3D12Backend::PrepareEncodedSlots(EncodedPalettePool& pool, const D3D12_RESOURCE_DESC& shape,
                                        uint64_t page_capacity) {
    if (pool.attempted) return pool.ready;
    if (!PrepareArrayDecoder()) {
        pool.attempted = true;
        return false;
    }
    if (pool.layout == PackedPaletteMipLayout::Square128)
        return PrepareSmallPalette(pool, shape, page_capacity);

    pool.attempted = true;
#if defined(TEMP_RECOMP_PREBUILT_PACKED_PALETTE_MIP_CHAIN)
    if (temp_recomp::GpuImageDecodeShader(std::getenv("TEMP_RECOMP_GPU_MORTON")) == temp_recomp::GpuImageDecodeHlsl)
        (void)pool.chain->Initialize(*dev_.Get(), {PackedPaletteMipChainCS, sizeof(PackedPaletteMipChainCS)});
#endif
    if (!pool.chain->Ready()) return false;
    std::array<std::shared_ptr<NativeArraySlice>, kEncodedSlots> slots;
    const unsigned slice_count = std::min(initial_decoded_slots_, 4u);
    static_assert(kEncodedSlots == temp_recomp::D3D12PalettePreparation::SlotCount);
    for (unsigned start = 0; start < initial_decoded_slots_; start += slice_count) {
        auto array = temp_recomp::D3D12TextureArray::Create(*dev_.Get(), shape, slice_count,
                                                           &texture_allocation_sizes_);
        if (!array) return false;
        for (unsigned index = start; index < start + slice_count; ++index) {
            slots[index] = array->Reserve();
            if (!slots[index]) return false;
        }
    }
    pool.ready = pool.slots.InitializePrefix(std::span(slots).first(initial_decoded_slots_));
    if (pool.ready) pool.decoded_shape = shape;
    return pool.ready;
}

D3D12Backend::EncodedPalettePool::Slots::SlotPair D3D12Backend::GrowDecodedSlots(EncodedPalettePool& pool) {
    EncodedPalettePool::Slots::SlotPair slots;
    if (pool.growth_failed) return slots;
    try {
        auto array = temp_recomp::D3D12TextureArray::Create(*dev_.Get(), pool.decoded_shape,
            static_cast<UINT>(slots.size()), &texture_allocation_sizes_, true);
        if (array) {
            for (auto& slot : slots) slot = array->Reserve();
            if (slots.front() && slots.back()) return slots;
        }
    } catch (const std::bad_alloc&) {
        // Optional growth cannot take an otherwise usable decoder offline.
    }
    pool.growth_failed = true;
    return {};
}

std::shared_ptr<const EncodedPaletteColours> D3D12Backend::StoreEncodedColours(
    std::shared_ptr<const PaletteVersion> colours) {
    const auto view = colours->View();
    constexpr auto table_bytes = 256 * sizeof(uint32_t);
    std::weak_ptr<const EncodedPaletteColours>* available = nullptr;
    for (auto& slot : encoded_colours_) {
        if (auto entry = slot.lock()) {
            const auto other = entry->colours->View();
            if (other.colours == view.colours || std::memcmp(other.colours, view.colours, table_bytes) == 0)
                return entry;
        } else if (!available) {
            available = &slot;
        }
    }
    // Falls back to the ordinary inline palette after the bounded set fills.
    if (!available) return {};
    auto page = encoded_colour_append_.lock();
    if (!page || table_bytes > page->Capacity() - page->Used()) {
        page = std::make_shared<temp_recomp::D3D12EncodedTexturePage>();
        const auto status = page->Initialize(*dev_.Get(), D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
        if (status == E_OUTOFMEMORY) return {};
        if (FAILED(status)) throw std::runtime_error("Native encoded colour page allocation failed");
    }
    auto entry = std::make_shared<EncodedPaletteColours>();
    entry->page = page;
    entry->colours = std::move(colours);
    const auto upload = Upload(table_bytes, 4);
    if (!upload.cpu || !upload.res) throw std::runtime_error("Native encoded colour staging missing");
    std::memcpy(upload.cpu, view.colours, table_bytes);
    auto& commands = *List();
    page->Retain(CurrentFrame().garbage, image_resource_retention_epoch_);
    const auto status = page->Append(commands, *upload.res, upload.off, table_bytes, entry->address);
    if (status != S_OK) throw std::runtime_error("Native encoded colour append failed");
    page->RecordUse(fence_.Submitted() + 1);
    *available = entry;
    encoded_colour_append_ = page;
    return entry;
}

std::shared_ptr<const EncodedPaletteImage> D3D12Backend::StoreEncodedPalette(
    const D3D12_RESOURCE_DESC& shape, const ImageView& view, const uint32_t* palette) {
    const bool compact_128 = shape.Width == 128 && shape.Height == 128 && shape.MipLevels == 8;
    const bool compact_256 = shape.Width == 256 && shape.Height == 256 && shape.MipLevels == 6;
    if ((!compact_128 && !compact_256) || shape.DepthOrArraySize != 1 ||
        view.description.shadow || (view.description.flags & ImageCube) ||
        !(view.description.flags & ImagePalette) || !view.reader || !view.reader->WantsResource() ||
        !AllowsArraySampling()) return {};
    auto colours = FullImagePalette(view, palette);
    if (!colours) return {};
    const auto* guest = dynamic_cast<const temp_recomp::GuestImageBacking*>(view.reader);
    const auto backing = guest ? guest->AllocationLifetime() : nullptr;
    const auto* encoded = dynamic_cast<const temp_recomp::EncodedImageReader*>(view.reader);
    if (!encoded || !backing || backing->Released()) return {};

    const auto layout = compact_128 ? PackedPaletteMipLayout::Square128 : PackedPaletteMipLayout::Square256;
    auto& pool = PalettePool(layout);
    std::array<temp_recomp::GpuImageInput, EncodedPaletteImage::max_levels> inputs;
    std::array<temp_recomp::GpuImageDecodePlan, EncodedPaletteImage::max_levels> plans;
    uint64_t bytes = 0;
    for (unsigned level = 0; level < shape.MipLevels; ++level) {
        auto& input = inputs[level];
        if (!encoded->EncodedLevel(view, 0, level, palette, input) ||
            input.encoding != temp_recomp::GpuImageEncoding::Palette8 ||
            input.palette.data() != palette || input.palette.size() != 256 ||
            !input.morton ||
            input.width != shape.Width >> level || input.height != shape.Height >> level) return {};
        const auto plan = temp_recomp::PlanGpuImageDecode(input);
        if (!plan) return {};
        plans[level] = *plan;
        bytes += plan->AlignedSourceBytes();
    }
    const auto inline_bytes = bytes + inputs.front().palette.size_bytes();
    if (inline_bytes > kEncodedPageBytes) return {};
    const auto capacity_for = [](uint64_t record_bytes) {
        return temp_recomp::D3D12EncodedTexturePage::PackedCapacity(kEncodedPageBytes, record_bytes);
    };
    if (!PrepareEncodedSlots(pool, shape, capacity_for(bytes))) return {};
    auto shared_colours = StoreEncodedColours(std::move(colours));
    const auto total = shared_colours ? bytes : inline_bytes;
    const auto capacity = capacity_for(total);
    if ((!pool.page || total > pool.page->Capacity() - pool.page->Used()) &&
        !temp_recomp::D3D12EncodedTexturePage::RewindExhausted(pool.page, total, encoded_completion_)) {
        auto page = std::make_shared<temp_recomp::D3D12EncodedTexturePage>();
        const auto status = page->Initialize(*dev_.Get(), capacity);
        if (status == E_OUTOFMEMORY) return {};
        if (FAILED(status)) throw std::runtime_error("Native encoded texture page allocation failed");
        pool.page = std::move(page);
    }

    auto version = std::make_shared<EncodedPaletteImage>();
    version->layout = layout;
    version->page = pool.page;
    if (std::ranges::any_of(std::span(inputs).first(shape.MipLevels),
                            [](const auto& mip) { return !mip.morton; }))
        version->custom_plans = std::make_unique<const EncodedPaletteImage::MipPlans>(plans);
    const auto upload = Upload(total, 4);
    if (!upload.cpu || !upload.res) throw std::runtime_error("Native encoded palette staging missing");
    uint64_t offset = 0;
    for (unsigned level = 0; level < shape.MipLevels; ++level) {
        const auto size = plans[level].AlignedSourceBytes();
        if (!temp_recomp::CopyGpuImageDecodeInput(inputs[level], plans[level], {upload.cpu + offset, size}, false))
            throw std::runtime_error("Native encoded palette staging failed");
        offset += size;
    }
    if (!shared_colours) std::memcpy(upload.cpu + bytes, palette, inputs.front().palette.size_bytes());

    auto& commands = *List();
    version->page->Retain(CurrentFrame().garbage, image_resource_retention_epoch_);
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
    const auto status = version->page->Append(commands, *upload.res, upload.off, total, address);
    if (status != S_OK) throw std::runtime_error("Native encoded texture append failed");
    version->source = address;
    version->palette = shared_colours ? shared_colours->address : address + bytes;
    version->shared_colours = std::move(shared_colours);
    version->page->RecordUse(fence_.Submitted() + 1);
    return version;
}

void D3D12Backend::FinishImageCompute() {
    if (ext_) {
        draw_bindings_.Reset(false);
        return;
    }
    draw_bindings_.InvalidatePipeline();
    [[maybe_unused]] static const bool reported = [] {
        LOGR("native image compute: graphics state retained");
        return true;
    }();
}

void D3D12Backend::DecodeStoredPalette(const EncodedPaletteImage& image, ID3D12Resource& target,
                                       NativeArraySlice* slice, uint32_t index) {
    if (!image.page) throw std::logic_error("Stored native palette image lost its encoded source");
    const auto& decoder = slice ? array_decoder_ : image_decoder_;
    D3D12_GPU_DESCRIPTOR_HANDLE null_source{};
    const auto mip_count = image.MipCount();
    const bool reused_views = slice && !decoder.ExpandsPalette()
        && slice->CopyDecodeViews(*dev_.Get(), mip_count, srv_addresses_.Cpu(index));
    if (reused_views) {
        [[maybe_unused]] static const bool reported = [] {
            LOGR("native stored palette: immutable mip UAV block copied");
            return true;
        }();
    } else {
        const auto desc = target.GetDesc();
        std::array<D3D12_UNORDERED_ACCESS_VIEW_DESC, EncodedPaletteImage::max_levels> storage;
        auto uavs = std::span(storage).first(mip_count);
        for (unsigned level = 0; level < uavs.size(); ++level) {
            const auto view = decoder.DestinationView(desc, level, slice ? slice->Index() : 0);
            if (!view) throw std::logic_error("Stored native palette image has invalid destination");
            uavs[level] = *view;
        }
        if (decoder.ExpandsPalette()) {
            const auto view = decoder.NullExpansionView();
            dev_->CreateShaderResourceView(nullptr, &view, srv_addresses_.Cpu(index + uavs.size()));
            null_source = srv_addresses_.Gpu(index + uavs.size());
        }
        for (unsigned level = 0; level < uavs.size(); ++level)
            dev_->CreateUnorderedAccessView(&target, nullptr, &uavs[level], srv_addresses_.Cpu(index + level));
    }

    auto* commands = List();
    // The decoded slot keeps its own texture; this command list owns the
    // encoded input through the fence that covers the actual decode.
    auto& owners = CurrentFrame().garbage;
    image.page->Retain(owners, image_resource_retention_epoch_);
    if (image.shared_colours)
        image.shared_colours->page->Retain(owners, image_resource_retention_epoch_);
    if (!slice) owners.emplace_back(&target);
    auto state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (slice) slice->Transition(*commands, state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    else Transition(&target, state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const auto& chain = *PalettePool(image.layout).chain;
    // Publication validates each mip and packs the aligned Morton levels
    // consecutively in one page, immediately followed by their palette.
    if (slice && chain.Ready() && !image.custom_plans) {
        chain.Record(*commands, image.source, image.palette, srv_addresses_.Gpu(index));
        [[maybe_unused]] static const bool reported = [] {
            LOGR("native packed palette chain: single-dispatch array decode");
            return true;
        }();
    } else {
        const auto dispatch = decoder.BindMipCommands(commands, null_source);
        auto source = image.source;
        const auto plans = image.Plans();
        for (unsigned level = 0; level < mip_count; ++level) {
            const auto& plan = plans[level];
            dispatch.Dispatch(plan, source, srv_addresses_.Gpu(index + level), image.palette);
            source += plan.AlignedSourceBytes();
        }
    }
    if (slice) slice->Transition(*commands, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, state);
    else Transition(&target, state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    image.page->RecordUse(fence_.Submitted() + 1);
    if (image.shared_colours) image.shared_colours->page->RecordUse(fence_.Submitted() + 1);
    FinishImageCompute();
}

ID3D12Resource* D3D12Backend::MaterializeEncodedPalette(const EncodedPaletteImage& image) {
    if (image.standalone) return image.standalone.Get();
    D3D12_RESOURCE_DESC shape{};
    shape.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    shape.Height = image.layout == PackedPaletteMipLayout::Square128 ? 128 : 256;
    shape.Width = shape.Height;
    shape.DepthOrArraySize = shape.SampleDesc.Count = 1;
    shape.MipLevels = image.MipCount();
    shape.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    shape.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    ComPtr<ID3D12Resource> output;
    const auto status = dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &shape,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&output));
    if (FAILED(status)) throw std::runtime_error("Native palette fallback texture allocation failed");
    const auto index = AllocSrvSlots(shape.MipLevels + unsigned(image_decoder_.ExpandsPalette()));
    DecodeStoredPalette(image, *output.Get(), nullptr, index);
    image.standalone = std::move(output);
    // DecodeStoredPalette holds the destination on this command allocator.
    image.held_retention_epoch = image_resource_retention_epoch_;
    image.page.reset();
    image.shared_colours.reset();
    return image.standalone.Get();
}

ID3D12Resource* D3D12Backend::BindEncodedPalette(const std::shared_ptr<const EncodedPaletteImage>& image,
    const ImageView& view, int stage, DrawTextures& stages, bool allow_array,
    temp_recomp::D3D12SrvSource* source) {
    NativeArraySlice* slice = nullptr;
    if (allow_array && !image->standalone) {
        const auto record = [this](NativeArraySlice& output, const EncodedPaletteImage& input) {
            const auto index = AllocSrvSlots(input.MipCount());
            DecodeStoredPalette(input, output.ResourceForSlice(), &output, index);
            return S_OK;
        };
        auto& pool = PalettePool(image->layout);
        using SlotPair = EncodedPalettePool::Slots::SlotPair;
        auto status = pool.slots.Bind(image, encoded_completion_, slice, record, [&](bool pressure) {
            return pressure ? SlotPair{} : GrowDecodedSlots(pool);
        });
        if (status == S_FALSE) {
            encoded_completion_ = fence_->GetCompletedValue();
            status = pool.slots.Bind(image, encoded_completion_, slice, record,
                                    [&](bool) { return GrowDecodedSlots(pool); });
        }
        if (FAILED(status)) throw std::runtime_error("Native decoded palette slot selection failed");
        if (slice) {
            stages.info[stage].flags |= kTexArraySlice;
            stages.sv[stage] = slice->SamplingView();
            stages.sources[stage] = source;
            return &slice->ResourceForSlice();
        }
    }

    auto* resource = MaterializeEncodedPalette(*image);
    if (image->held_retention_epoch != image_resource_retention_epoch_) {
        CurrentFrame().garbage.emplace_back(resource);
        image->held_retention_epoch = image_resource_retention_epoch_;
    }
    FillImageView(DXGI_FORMAT_R8G8B8A8_UNORM, image->MipCount(), nullptr, view.description, stages.sv[stage]);
    stages.sources[stage] = source;
    return resource;
}


void D3D12Backend::PromotePackedPalette(ComPtr<ID3D12Resource>& resource, DXGI_FORMAT& format,
                                        std::optional<temp_recomp::PaletteChannels>& packed, DrawTextures& stages,
                                        int stage) {
    if (!packed) return;
    const auto source = resource->GetDesc();
    auto desc = source;
    desc.Alignment = 0;
    desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    std::array<temp_recomp::PaletteExpansionViews,15> plans;
    if (!desc.MipLevels || desc.MipLevels > plans.size())
        throw std::logic_error("Packed palette image has invalid level count");
    for (unsigned level = 0; level < desc.MipLevels; ++level) {
        const auto plan = temp_recomp::PlanPaletteExpansion(source,desc,level,*packed);
        if (!plan) throw std::logic_error("Packed palette promotion has incompatible images");
        plans[level] = *plan;
    }

    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    ComPtr<ID3D12Resource> full;
    if (FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&full))))
        throw std::runtime_error("Unable to allocate full palette texture");

    auto raw = CurrentFrame().upload_gpu;
    if (!raw) {
        const auto owned = Upload(4,4);
        if (!owned.gpu || !owned.cpu) throw std::runtime_error("Palette promotion upload binding failed");
        std::memset(owned.cpu,0,4);
        raw = owned.gpu;
    }
    const auto slot = AllocSrvSlots(2 * desc.MipLevels);
    auto* previous = resource.Get();
    CurrentFrame().garbage.push_back(resource);
    auto state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Transition(previous, state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    const auto mapping = temp_recomp::PaletteComponentBits(*packed);
    const auto expansion = image_decoder_.BindExpansionCommands(List(), raw);
    for (unsigned level = 0; level < desc.MipLevels; ++level) {
        const auto at = slot + 2 * level;
        const auto& plan = plans[level];
        dev_->CreateShaderResourceView(previous,&plan.source,srv_addresses_.Cpu(at));
        dev_->CreateUnorderedAccessView(full.Get(),nullptr,&plan.output,srv_addresses_.Cpu(at+1));
        const auto srv = srv_addresses_.Gpu(at);
        const auto uav = srv_addresses_.Gpu(at+1);
        expansion.Dispatch(plan.width,plan.height,mapping,srv,uav);
    }
    auto full_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    Transition(full.Get(),full_state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    // These views belong to the draw still being prepared. GPU work already
    // submitted keeps its original descriptors and the retained compact object.
    stages.RebindPromotedPalette(stage, previous, full.Get());
    resource = std::move(full);
    format = DXGI_FORMAT_R8G8B8A8_UNORM;
    packed.reset();
    FinishImageCompute();
}

void D3D12Backend::PromoteImageResource(const D3D12ImageResource& image, DrawTextures& stages, int stage) {
    if (!image.packed_palette) return;
    PromotePackedPalette(image.res, image.format, image.packed_palette, stages, stage);
    // Reclaimable frame owners must pin the new physical resource as well.
    image.held_retention_epoch = 0;
    const auto it = textures_.find(image.cache_key);
    if (it != textures_.end() && it->second.image_resource.get() == &image) {
        it->second.res = image.res;
        it->second.fmt = image.format;
        it->second.packed_palette.reset();
    }
}
bool D3D12ImageResource::Level(uint32_t face,uint32_t level,std::vector<uint8_t>&scratch,temp_recomp::ImageRows&rows,bool&borrowed)const{
    auto* owner = static_cast<D3D12Backend*>(srv_attachment.DeviceOwner());
    if(!owner)throw std::logic_error("Native image readback outlived its device");
    if(GetCurrentThreadId()!=thread)throw std::logic_error("Native image readback requires its renderer thread");
    borrowed=false;return owner->ReadImageResource(*this,face,level,scratch,rows);
}
bool D3D12Backend::ReadImageResource(const D3D12ImageResource&image,uint32_t face,uint32_t level,std::vector<uint8_t>&out,temp_recomp::ImageRows&result){
    const auto& description = image.description;
    const uint32_t faces = description.flags & ImageCube ? 6 : 1;
    if (!image_resource_srvs_.Owns(image.srv_attachment) || (!image.res && !image.encoded) || face >= faces || level >= image.levels)
        return false;

    auto* texture = image.encoded ? MaterializeEncodedPalette(*image.encoded) : image.res.Get();
    const uint32_t subresource = image.array_slice ? image.array_slice->Subresource(level) : face * image.levels + level;
    const auto transfer = temp_recomp::D3D12TextureTransfer::Query(*dev_.Get(), texture->GetDesc(), subresource);
    if (!transfer) return false;
    temp_recomp::D3D12ReadbackBuffer readback;
    if (FAILED(transfer.CreateReadback(*dev_.Get(), readback)))
        throw std::runtime_error("Native image readback allocation failed");
    auto& commands = *List();
    // The GPU can still use both resources if submission or the wait fails.
    // Hold the array slice itself so its subresource cannot be reassigned.
    auto& frame = CurrentFrame();
    frame.garbage.push_back(readback);
    if (image.array_slice) frame.array_slices.push_back(image.array_slice);
    else frame.garbage.emplace_back(texture);

    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    if (image.array_slice)
        image.array_slice->Transition(commands, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    else Transition(texture, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transfer.RecordReadback(commands, texture, subresource, readback.Get());
    if (image.array_slice)
        image.array_slice->Transition(*List(),D3D12_RESOURCE_STATE_COPY_SOURCE,state);
    else Transition(texture,state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Submit(true, GpuWaitReason::Readback);

    // CPU readers require canonical BGRA rows. Only a sampler that needs the
    // full texture format should replace the cached GPU resource.
    const bool rgba_to_bgra = image.format == DXGI_FORMAT_R8G8B8A8_UNORM && description.format == ImageFormat::Bgra8;
    result = transfer.ReadPacked(*readback.Get(), out, image.packed_palette ? &*image.packed_palette : nullptr, rgba_to_bgra);
    return true;
}
bool NativeImageOwnerFastEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_IMAGE_OWNER_FAST");
        if(v&&!std::strcmp(v,"0"))return false;if(!v||!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_IMAGE_OWNER_FAST must be 0 or 1");}();return enabled;
}
// The caller already looked up the cache by opaque.get(). Equal live control
// blocks therefore also identify the same pointee. Null/non-owning aliases keep
// the original pointer comparison;they cannot establish live ownership.
void D3D12Backend::ExpandArraySlice(ComPtr<ID3D12Resource>& resource,
                                      std::shared_ptr<NativeArraySlice>& slice) {
    if (!slice) return;
    ComPtr<ID3D12Resource> full;
    if (FAILED(slice->CreateDetachTarget(*dev_.Get(), full)))
        throw std::runtime_error("Native array slice fallback texture allocation failed");
    CurrentFrame().array_slices.push_back(slice);
    CurrentFrame().garbage.push_back(full);
    slice->RecordDetach(*List(), *full.Get());
    resource = std::move(full);
    slice.reset();
}

void D3D12Backend::ExpandArrayImage(D3D12ImageResource const& image) {
    ExpandArraySlice(image.res,image.array_slice);
    image.held_retention_epoch = 0;
    const auto it = textures_.find(image.cache_key);
    if (it != textures_.end() && it->second.image_resource.get() == &image) {
        it->second.res = image.res;
        it->second.array_slice.reset();
    }
}

void D3D12Backend::RetainImageSlice(D3D12ImageResource const& image) {
    if (image.held_retention_epoch == image_resource_retention_epoch_) return;
    if (image.array_slice) CurrentFrame().array_slices.push_back(image.array_slice);
    else CurrentFrame().garbage.push_back(image.res);
    image.held_retention_epoch = image_resource_retention_epoch_;
}
ID3D12Resource* D3D12Backend::BindImageResource(int stage, const ImageView& view,
    const std::shared_ptr<const ImageResource>& opaque, DrawTextures& stages, const PaletteView* palette,
    const State* draw_state) {
    // An owning opaque argument already pins the complete call. Type-check
    // without another strong copy;non-owning inputs retain their existing
    // caller lifetime requirement.
    const bool fast=NativeImageOwnerFastEnabled();
    const auto held=fast?std::shared_ptr<const D3D12ImageResource>{}:std::dynamic_pointer_cast<const D3D12ImageResource>(opaque);
    const auto*image=fast?dynamic_cast<const D3D12ImageResource*>(opaque.get()):held.get();
    if(!image||!image_resource_srvs_.Owns(image->srv_attachment)||(!image->res && !image->encoded))throw std::logic_error("Native image belongs to another or expired device");
    auto shape=view.description,stored=image->description;shape.flags&=~uint8_t(ImageRectCoordinates);stored.flags&=~uint8_t(ImageRectCoordinates);
    if(shape!=stored||view.layout_token!=image->layout)throw std::invalid_argument("Native image resource layout mismatch");
    if(view.description.flags&ImagePalette){if(!palette||!image->palette||!image->palette->Matches(*palette))throw std::invalid_argument("Native indexed image palette version mismatch");}
    else if(image->palette)throw std::invalid_argument("Native indexed image used without palette layout");
    if (image->encoded) {
        if (view.identity == image->texture_identity) image->texture_frame = presents_ + 1;
        return BindEncodedPalette(image->encoded, view, stage, stages, draw_state && AllowsArraySampling(),
                                  &image_resource_srvs_.Get(image->srv_attachment));
    }
    if (image->array_slice && (!draw_state || !AllowsArraySampling()))
        ExpandArrayImage(*image);
    if (image->packed_palette && (!draw_state || !AllowsPackedPalette(*draw_state, stage)))
        PromoteImageResource(*image, stages, stage);
    // Palette identity was validated above. The image identity completes the
    // cache key. A version drawn after eviction only updates its own frame.
    if (view.identity == image->texture_identity) image->texture_frame = presents_ + 1;

    // A synchronous/empty completion may reclaim this frame's references
    // without presenting. Deduplicate only within the actual retention epoch.
    RetainImageSlice(*image);
    if (image->array_slice) {
        stages.info[stage].flags |= kTexArraySlice;
        stages.sv[stage] = image->array_slice->SamplingView();
    } else {
        FillImageView(image->format, image->levels, image->packed_palette ? &*image->packed_palette : nullptr,
                      view.description, stages.sv[stage]);
    }
    if (use_srv_sources_) {
        stages.sources[stage] = &image_resource_srvs_.Get(image->srv_attachment);
    }
    if (view.description.shadow) stages.info[stage].shadow = view.description.shadow;
    return image->res.Get();
}
bool ReadImageLevel(const ImageView&v,uint32_t face,uint32_t level,const uint32_t*palette,bool direct,
                    std::vector<uint8_t>&scratch,temp_recomp::ImageRows&rows,bool&borrowed) {
    if(v.reader)return v.reader->Level(v,face,level,palette,direct,scratch,rows,borrowed);
    borrowed=true;return temp_recomp::PackedImageLevel(v,face,level,rows);
}
bool D3D12Backend::UploadImageWithLayout(Tex&tx,const ImageView&v,const uint32_t*palette,bool same){
    const unsigned faces=(v.description.flags&ImageCube)?6:1,count=faces*tx.levels;
    if(count<=1||draw_history_.Enabled()||ext_||g_shader_hooks||cap_||native_recording_||srv_history_)return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(temp_recomp::ObservingConsumerInput())return false;
#endif
    const auto desc = tx.res->GetDesc();
    const auto shape = temp_recomp::Texture2DFootprints::Describe(desc);
    const bool direct = shape && shape.levels == tx.levels && count <= shape.subresources;
    temp_recomp::TextureUploadLayout layout;
    if (!direct && !temp_recomp::PrepareTextureUploadLayout(dev_.Get(), desc, count, layout))
        return false;
    D3D12_RESOURCE_STATES state=same && tx.pending_upload != PendingImageUpload::Copy
        ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST;
    Transition(tx.res.Get(),state,D3D12_RESOURCE_STATE_COPY_DEST);
    tx.pending_upload = PendingImageUpload::Copy;
    std::vector<uint8_t> scratch;
    // Preserve per-level source reads,allocation/copy order and native upload
    // ownership. A reader may perform GPU readback;no slice crosses that call.
    for(unsigned f=0;f<faces;++f)for(unsigned l=0;l<tx.levels;++l){temp_recomp::ImageRows rows;bool borrowed=false;
        if(!ReadImageLevel(v,f,l,palette,true,scratch,rows,borrowed))throw std::runtime_error("Invalid native image level; upload not submitted");
        if(borrowed){++g_perf.direct_tex_levels;g_perf.direct_tex_bytes+=uint64_t(rows.row_bytes)*rows.rows*rows.slices;}
        const auto transfer = direct ? shape.TransferAt(l) :
            temp_recomp::D3D12TextureTransfer::FromUploadLayout(layout, f * tx.levels + l);
        UploadTextureLevel(tx, f, l, rows, transfer);
    }
    Transition(tx.res.Get(),state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    tx.pending_upload = PendingImageUpload::None;
    return true;
}

// Use the same extent proof for a newly admitted image and later revisions
// of an existing GPU texture. A valid encoded span alone does not prove the
// shader will write the whole destination mip.
static std::optional<temp_recomp::GpuImageDecodePlan> PlanGpuImageMip(
    const ImageDescription& image, unsigned level, const temp_recomp::GpuImageInput& input) {
    if (level >= image.levels || level >= 32 ||
        input.width != std::max(image.width >> level, 1u) ||
        input.height != std::max(image.height >> level, 1u)) return {};
    return temp_recomp::PlanGpuImageDecode(input);
}

bool D3D12Backend::CanDecodeImageOnGpu(const ImageView&v,const uint32_t*palette){
    const auto&d=v.description;
    if(!image_decode_enabled_||!image_decoder_.Ready()||ext_||g_shader_hooks||cap_||native_recording_||draw_history_.Enabled()||srv_history_||
       d.format!=ImageFormat::Bgra8||d.shadow||d.depth!=1||(d.flags&ImageCube)||uint64_t(d.width)*d.height<16384)return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(temp_recomp::ObservingConsumerInput())return false;
#endif
    const auto*reader=dynamic_cast<const temp_recomp::EncodedImageReader*>(v.reader);if(!reader)return false;
    for (unsigned level = 0; level < d.levels; ++level) {
        temp_recomp::GpuImageInput input;
        if (!reader->EncodedLevel(v, 0, level, palette, input) || !PlanGpuImageMip(d, level, input) ||
            (!input.morton && input.encoding == temp_recomp::GpuImageEncoding::Bgra8)) return false;
    }
    return true;
}
void D3D12Backend::UploadGpuDecodedImage(Tex&tx,const ImageView&v,const uint32_t*palette,bool same){
    const auto*reader=dynamic_cast<const temp_recomp::EncodedImageReader*>(v.reader);if(!reader)throw std::logic_error("Encoded GPU image lost its decoder");
    const bool retry = tx.pending_upload == PendingImageUpload::Decode;
    D3D12_RESOURCE_STATES state=retry ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS :
        same ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST;
    struct RestoreArrayState {
        const NativeArraySlice* slice = nullptr;
        ID3D12GraphicsCommandList* list = nullptr;

        ~RestoreArrayState() {
            if (slice)
                slice->Transition(*list, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
    } array_write;
    if (tx.array_slice) {
        CurrentFrame().array_slices.push_back(tx.array_slice);
        auto* list = List();
        tx.array_slice->Transition(*list, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        // Staging leaves this list open. Restore sampling state even when a
        // later mip fails so the fence-owned lease can return to the array.
        array_write.list = list;
        array_write.slice = tx.array_slice.get();
    } else {
        if (retry) {
            // A failed decode can have recorded writes on an earlier list.
            // The retry overwrites every mip, so order the old UAV writes first.
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = tx.res.Get();
            List()->ResourceBarrier(1, &barrier);
        } else {
            Transition(tx.res.Get(), state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        if (!(v.description.flags & ImagePalette))
            tx.pending_upload = PendingImageUpload::Decode;
    }
    auto& decoder = tx.array_slice ? array_decoder_ : image_decoder_;
    const auto palette_owner = FullImagePalette(v, palette);
    const auto palette_hash = palette_owner ? palette_owner->ContentHash() : 0;
    // Raw tables and different compact encodings cannot share GPU bytes.
    // The stored count and both shifts determine the remapped words.
    const auto encoding = tx.packed_palette ? 1u | (uint32_t(tx.packed_palette->stored) << 8) |
        (uint32_t(tx.packed_palette->shifts[0]) << 16) | (uint32_t(tx.packed_palette->shifts[1]) << 24) : 0u;
    D3D12_GPU_VIRTUAL_ADDRESS shared_palette=0;
    std::optional<temp_recomp::D3D12ImageDecoder::BoundMipCommands> commands;
    const auto compact_desc = tx.packed_palette
        ? std::optional<D3D12_RESOURCE_DESC>(tx.res->GetDesc()) : std::nullopt;
    const bool shared_expansion = decoder.ExpandsPalette();
    uint32_t mip_slots = 0;
    D3D12_GPU_DESCRIPTOR_HANDLE null_source{};
    if (tx.array_slice) mip_slots = AllocSrvSlots(tx.levels);
    if (shared_expansion) {
        // One extra descriptor per upload, including all mip levels. Keeping
        // it beside the UAVs prevents rollover from invalidating the table.
        mip_slots = AllocSrvSlots(tx.levels + 1);
        const auto view = image_decoder_.NullExpansionView();
        dev_->CreateShaderResourceView(nullptr,&view,srv_addresses_.Cpu(mip_slots + tx.levels));
        null_source = srv_addresses_.Gpu(mip_slots + tx.levels);
    }
    for(unsigned level=0;level<tx.levels;++level){
        temp_recomp::GpuImageInput input;if(!reader->EncodedLevel(v,0,level,palette,input))throw std::runtime_error("Encoded GPU level became unavailable");
        const auto plan = PlanGpuImageMip(v.description, level, input);
        if (!plan) throw std::runtime_error("Encoded GPU level has invalid bounds or dimensions");
        // Reuse only the renderer's immutable palette and only within this
        // upload. The frame owns the bytes until every mip dispatch completes.
        const bool paletted = input.encoding == temp_recomp::GpuImageEncoding::Palette8;
        const bool share = paletted && input.palette.data() == palette;
        auto palette_gpu = share ? shared_palette : 0;
        if (share && !palette_gpu && palette_owner) {
            palette_gpu = command_palettes_.Find(palette_hash, palette, encoding);
        }
        const auto encoded_bytes = plan->AlignedSourceBytes();
        const auto upload_bytes = palette_gpu ? encoded_bytes : plan->upload_bytes;
        auto allocation = Upload(upload_bytes, 4);
        const bool compact = tx.packed_palette.has_value();
        if (compact && !share)
            throw std::logic_error("Compact palette decode requires the captured table");
        if (!allocation.cpu || !temp_recomp::CopyGpuImageDecodeInput(input, *plan,
                {allocation.cpu, upload_bytes}, !palette_gpu && !compact))
            throw std::runtime_error("Encoded GPU input upload failed");
        if (compact && !palette_gpu && !temp_recomp::RemapCompactPalette(input.palette, *tx.packed_palette,
                {allocation.cpu + encoded_bytes, upload_bytes - encoded_bytes}))
            throw std::runtime_error("Compact palette upload remap failed");
        if (!palette_gpu) {
            palette_gpu = paletted ? allocation.gpu + encoded_bytes : allocation.gpu;
            if (share && palette_owner)
                command_palettes_.Remember(palette_hash, palette_owner, palette, palette_gpu, encoding);
        }
        if (share) shared_palette = palette_gpu;
        const auto slot=(shared_expansion || tx.array_slice) ? mip_slots + level : AllocSrvSlots(1);
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        if (tx.array_slice) {
            const auto view = decoder.DestinationView(tx.res->GetDesc(),level,tx.array_slice->Index());
            if (!view) throw std::logic_error("Invalid native array mip destination");
            uav = *view;
        } else if (compact) {
            const auto view = image_decoder_.CompactPaletteView(*compact_desc, level);
            if (!view) throw std::logic_error("Invalid native compact palette destination");
            uav = *view;
        } else {
            uav.Format=DXGI_FORMAT_R8G8B8A8_UINT;
            uav.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
            uav.Texture2D.MipSlice=level;
        }
        dev_->CreateUnorderedAccessView(tx.res.Get(),nullptr,&uav,srv_addresses_.Cpu(slot));
        // Upload and descriptor allocation keep this command list open.
        // EncodedLevel only supplies CPU data. Bind once after the first
        // level has been prepared and republish its inputs for every mip.
        if (!commands) {
            commands.emplace(decoder.BindMipCommands(List(), null_source));
            // Later levels or staging can fail after replacing the graphics
            // pipeline. Invalidate its cached binding as soon as it changes.
            FinishImageCompute();
        }
        commands->Dispatch(*plan, allocation.gpu, srv_addresses_.Gpu(slot), palette_gpu);
        ++gpu_decoded_levels_;gpu_encoded_upload_bytes_+=upload_bytes;
        LOG_FIRST(1,"native GPU texture decode recorded: %ux%u encoding %u levels %u",input.width,input.height,unsigned(input.encoding),tx.levels);
    }
    if (!array_write.slice) {
        Transition(tx.res.Get(), state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        tx.pending_upload = PendingImageUpload::None;
    }
}
void D3D12Backend::UploadImage(Tex& tx,const ImageView&v,const uint32_t*palette,bool same) {
    if (std::exchange(tx.reused_sampled_state, false)) same = true;
    if(tx.gpu_decoded){UploadGpuDecodedImage(tx,v,palette,same);return;}
    if(UploadImageWithLayout(tx,v,palette,same))return;
    D3D12_RESOURCE_STATES st=same && tx.pending_upload != PendingImageUpload::Copy
        ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_COPY_DEST;
    Transition(tx.res.Get(),st,D3D12_RESOURCE_STATE_COPY_DEST);
    tx.pending_upload = PendingImageUpload::Copy;
    std::vector<uint8_t> scratch;
    const uint32_t faces=v.description.flags&ImageCube?6:1;
    for(uint32_t f=0;f<faces;++f)for(uint32_t l=0;l<tx.levels;++l){temp_recomp::ImageRows rows;bool borrowed=false;
        if(!ReadImageLevel(v,f,l,palette,true,scratch,rows,borrowed))throw std::runtime_error("Invalid native image level; upload not submitted");
        if(borrowed){++g_perf.direct_tex_levels;g_perf.direct_tex_bytes+=uint64_t(rows.row_bytes)*rows.rows*rows.slices;}
        UploadTextureLevel(tx,f,l,rows);
    }
    Transition(tx.res.Get(),st,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    tx.pending_upload = PendingImageUpload::None;
}
void FillImageView(DXGI_FORMAT format, uint32_t levels, const temp_recomp::PaletteChannels* packed_palette,
                   const ImageDescription& image, D3D12_SHADER_RESOURCE_VIEW_DESC& view) {
    if (packed_palette) {
        const auto& components = packed_palette->components;
        view.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
            components[0], components[1], components[2], components[3]);
    }
    temp_recomp::SetD3D12SampledTextureView(format, levels, image.flags & ImageCube, image.depth > 1, view);
}
// Target storage still has the original surface/CPU-mirror contract. Sampling
// it now uses native image dimensions and level rows, not a texture header.
void D3D12Backend::UploadImageTarget(Target& t, const ImageView& v, SurfaceWriteRevision write) {
    ++g_perf.rtups;if(v.description.shadow || v.description.format!=ImageFormat::Bgra8)return;
    if(!ValidImage(v))throw std::invalid_argument("Invalid native target image description");
    const bool over = !t.drawn && v.description.width == t.gw && v.description.height == t.gh &&
        t.read.size() == size_t(t.gw) * t.gh * 4;
    float uv[4] = {0, 0, 1, 1};
    // Rectangle aliases update the retained texels without scaling the full image.
    if ((v.description.flags & ImageRectCoordinates) && t.gw <= v.description.width && t.gh <= v.description.height) {
        uv[2] = float(t.gw) / v.description.width;
        uv[3] = float(t.gh) / v.description.height;
    }
    if (over) {
        LOG_FIRST(4, "d3d12: CPU pixels drawn over target %08X", t.data);
        UploadColorTarget(t, t.gw, t.gh, uv, true, write, [&](temp_recomp::SurfaceMemoryView upload) {
            if (t.native_memory) {
                if (!temp_recomp::StageSurfaceOverlayRows(TargetMemory(t), t.gw, t.gh, t.read, upload))
                    throw std::invalid_argument("Invalid surface overlay upload spans");
            } else {
                const auto pixels = LatchCpuChanges(t, guest_memory_);
                StageBgraRows(pixels, t.gw * 4, t.gw, t.gh, upload);
            }
        });
    } else {
        std::vector<uint8_t> scratch;
        temp_recomp::ImageRows rows;
        bool borrowed = false;
        if (!ReadImageLevel(v, 0, 0, nullptr, false, scratch, rows, borrowed))
            throw std::runtime_error("Invalid native target image rows");
        const uint32_t width = v.description.width, height = v.description.height;
        if (!rows.bytes.data() || rows.row_bytes < uint64_t(width) * 4 || rows.rows < height ||
            !rows.slices || !temp_recomp::ImageRegionFits(rows.bytes.size(), rows.row_pitch, uint64_t(width) * 4, height, 1))
            throw std::invalid_argument("Invalid native target pixel bounds");
        if (borrowed) {
            const auto data = reinterpret_cast<uintptr_t>(rows.bytes.data());
            const auto buffer = reinterpret_cast<uintptr_t>(scratch.data());
            if (!scratch.empty() && (data >= buffer ? data - buffer < scratch.size() : buffer - data < rows.bytes.size()))
                throw std::invalid_argument("Borrowed target rows alias decoder scratch");
        } else if (rows.bytes.data() != scratch.data() || rows.bytes.size() > scratch.size()) {
            throw std::invalid_argument("Native decoder returned unowned target scratch");
        }
        UploadColorRows(t, width, height, uv, write, rows.bytes, rows.row_pitch);
    }
    if(native_recording_)NativeRecordedUpload(t);
}
bool D3D12Backend::UseNativeBgraUpload() const {
    if (ext_ || g_shader_hooks || cap_ || native_recording_ || draw_history_.Enabled() || UsesSourceStateTables())
        return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (temp_recomp::ObservingConsumerInput()) return false;
#endif
    return true;
}

template<class FillRows>
bool D3D12Backend::TryDirectBgraSurface(Target& target, uint32_t width, uint32_t height,
                                       const float uv[4], bool overlay, FillRows&& fill) {
    if (!UseNativeBgraUpload() || !target.native_memory || target.depth || target.fmt != kBgra || !target.res ||
        !temp_recomp::CanCopyFullBgraSurface(target.res->GetDesc(), width, height, uv, target.range, overlay))
        return false;
    const uint32_t pitch = UploadPitch(width * 4);
    const auto upload = Upload(uint64_t(pitch) * height, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    if (!upload.cpu) throw std::runtime_error("Could not stage direct BGRA surface upload");
    fill(temp_recomp::SurfaceMemoryView{{upload.cpu, size_t(pitch) * height}, pitch});
    Transition(target.res.Get(), target.state, D3D12_RESOURCE_STATE_COPY_DEST);
    temp_recomp::RecordFullBgraSurface(*List(), *target.res.Get(), upload, width, height, pitch);
    Transition(target.res.Get(), target.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    bound_rt_ = bound_ds_ = nullptr;
    return true;
}

bool D3D12Backend::TryNativeSurfaceUpload(Target& t, const Surface& s, SurfaceWriteRevision write) {
    if(ext_||!native_surface_memory_)return false;
    ImageView image;
    if(SurfaceStorageBound(s.storage)){
        if(s.storage.image.description.shadow){++g_perf.native_surface_upload_skips;return true;}
        if(s.storage.raw_only||s.storage.image.description.format!=ImageFormat::Bgra8)throw std::invalid_argument("Native surface has no supported colour upload");
        UploadImageTarget(t, s.storage.image, write);++g_perf.native_surface_uploads;return true;
    }
    if(!s.header && SurfaceDescribed(s.native)){
        // A native application can update its own bounded mirror without a
        // source header/decoder. Epoch and storage lifetime belong to provider.
        auto memory=TargetMemory(t);if(memory.bytes.empty()){++g_perf.native_surface_upload_skips;return true;}
        temp_recomp::SurfaceRowsImage rows(memory);image=rows.View(t.data,t.gw,t.gh,write.epoch);
        UploadImageTarget(t, image, write);++g_perf.native_surface_uploads;return true;
    }
    if(!surface_upload_source_||!surface_upload_source_->Capture(s,image))return false;
    if(!ImageBound(image)){++g_perf.native_surface_upload_skips;return true;}
    if(image.description.shadow||image.description.format!=ImageFormat::Bgra8)throw std::invalid_argument("Invalid captured surface colour upload");
    UploadImageTarget(t, image, write);++g_perf.native_surface_uploads;return true;
}
// Optional snapshot-use census. Observe each immutable owner once per role,
// not once per draw;the reader owns deduplication and never changes GPU state.
static void ObserveImageBinding(const ImageView&v,ImageBindingUse use){
    static const bool enabled=[] {const char*s=std::getenv("TEMP_RECOMP_TRACE_TEXTURE_REUSE");
        if(!s||!std::strcmp(s,"0"))return false;if(!std::strcmp(s,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_TRACE_TEXTURE_REUSE must be 0 or 1");}();
    if(enabled&&v.reader)v.reader->ObserveBinding(use);
}
ID3D12Resource* D3D12Backend::BindImageTarget(const State&s,int stage,const ImageView&v,Target&t,DrawTextures&stages) {
    ObserveImageBinding(v,ImageBindingUse::Target);
    if(&t==draw_ds_){LOG_FIRST(8,"d3d12: stage %d samples depth buffer %08X it draws with",stage,t.data);return nullptr;}
    if (t.depth && (t.depth_storage == DXGI_FORMAT_R32G8X24_TYPELESS) != (v.description.shadow == kF24ShadowDepth))
        throw std::logic_error("Native depth image alias has an incompatible F24 representation");
    const bool feedback=&t==draw_rt_;stages.rt[stage]=true;stages.target_extent[stage]={t.gw,t.gh};
    if (!t.depth) {
        if (auto write = PendingCpuWrite(t, guest_memory_)) {
            ObserveImageBinding(v, ImageBindingUse::TargetUpload);
            UploadImageTarget(t, v, *write);
        }
    }
    TexInfo&info=stages.info[stage];info.kind=kTex2D;
    Target*rt=FindTarget(s.rt,false);float k=float(t.w)/(t.gw*stages.k[stage]);
    if(!t.depth&&k>kUpscaledMin&&rt&&rt!=&t&&(t.gw>rt->gw||t.gh>rt->gh)){stages.wide[stage]=k;stages.shrink[stage]=&t;info.flags|=kTexWide;}
    stages.sv[stage].Format=t.depth?DepthSample(t.depth_storage):t.fmt;
    // The target stores the alpha its draws wrote; a no-alpha texture format
    // over it reads alpha as one, as decoded textures of that format do.
    if(!t.depth&&(v.description.flags&ImageOpaqueAlpha))
        stages.sv[stage].Shader4ComponentMapping=D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0,1,2,
            D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
    stages.sources[stage]=feedback?&t.feedback_srv_source:&t.srv_source;
    if(feedback)return Feedback(t);
    Transition(t.res.Get(),t.state,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (t.depth) {
        info.shadow = v.description.shadow;
        if (info.shadow == kF24ShadowDepth) stages.f24_x_padding[stage] = t.dx;
    }
    return t.res.Get();
}
ID3D12Resource* D3D12Backend::BindImage(const State&s,int stage,const ImageView&v,DrawTextures&stages) {
    ++g_perf.native_images;const auto&d=v.description;TexInfo&info=stages.info[stage];
    info.kind=d.flags&ImageCube?kTexCube:d.depth>1?kTex3D:kTex2D;info.rect=uint8_t(d.flags&ImageRectCoordinates|d.signed_channels<<kTexSignedShift);
    if(d.signed_channels&&ImageCompressed(d.format))info.rect|=kTexSignedRaw;
    // Compressed, cube, volume and palette-index images cannot sample a
    // native render target, even when their source identity is reused.
    if (!(d.flags & (ImageCube | ImagePalette)) && d.depth == 1 && !ImageCompressed(d.format)) {
        const auto target = targets_.find(SizedTargetKey(v.identity, d.shadow != 0, d.width, d.height));
        if (target != targets_.end() && !TargetBackingReclaimed(target->second)) {
            if (d.format != ImageFormat::Bgra8 && !d.shadow)
                throw std::logic_error("Native image identity collides with an incompatible colour target");
            ++g_perf.native_image_targets;
            if (d.signed_channels) {
                // The target keeps the bytes its draws wrote.
                info.rect |= kTexSignedRaw;
                ImageView stored = v;
                stored.description.signed_channels = 0;
                return BindImageTarget(s, stage, stored, target->second, stages);
            }
            return BindImageTarget(s, stage, v, target->second, stages);
        }
        if (Target* depth = DepthBytesTarget(v)) {
            ++g_perf.native_image_targets;
            ObserveImageBinding(v, ImageBindingUse::Target);
            if (d.signed_channels) info.rect |= kTexSignedRaw;
            stages.rt[stage] = true;
            stages.target_extent[stage] = {depth->gw, depth->gh};
            // The byte of the texel each of red, green, blue and alpha reads
            const auto format = uint32_t(v.layout_token);
            const std::array<uint8_t, 4> order = format == 0x3f ? std::array<uint8_t, 4>{0, 1, 2, 3} :
                format == 0x40 ? std::array<uint8_t, 4>{1, 2, 3, 0} :
                format == 0x41 ? std::array<uint8_t, 4>{3, 2, 1, 0} : std::array<uint8_t, 4>{2, 1, 0, 3};
            stages.sv[stage].Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            stages.sv[stage].Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(order[0], order[1], order[2],
                d.flags & ImageOpaqueAlpha ? D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1 : order[3]);
            stages.sources[stage] = &depth->feedback_srv_source;
            return DepthBytes(*depth);
        }
    }
    ObserveImageBinding(v,ImageBindingUse::Texture);
    const auto& bound_palette = s.palette_views[size_t(stage)];
    const bool indexed = (d.flags & ImagePalette) != 0;
    if (v.reader && NativeImageOwnerFastEnabled()) {
        if (const auto borrowed = v.reader->BorrowResourceBinding(); borrowed.resource) {
            if (indexed && (!borrowed.palette || !borrowed.palette->Matches(bound_palette)))
                throw std::invalid_argument("Indexed GPU image does not match bound palette");
            // The immutable reader pins the resource for this bind. The
            // binder retains the actual GPU resources for queued use.
            const std::shared_ptr<const ImageResource> resource_view{
                std::shared_ptr<const ImageResource>{}, borrowed.resource};
            return BindImageResource(stage, v, resource_view, stages, indexed ? &bound_palette : nullptr, &s);
        }
    }
    const auto palette_version = indexed && v.reader ? v.reader->ResourcePalette() : nullptr;
    const bool paired_palette=palette_version&&palette_version->Matches(bound_palette);
    const auto allow_packed = [&] { return (d.flags & ImagePalette) && AllowsPackedPalette(s,stage); };
    if(v.reader)if(auto resource=v.reader->Resource()){
        if((d.flags&ImagePalette)&&!paired_palette)throw std::invalid_argument("Indexed GPU image does not match bound palette");
        return BindImageResource(stage,v,resource,stages,d.flags&ImagePalette?&bound_palette:nullptr,&s);
    }
    StagePalette palette{StagePalette::Uninitialized{}};
    if (d.flags & ImagePalette)
        ReadImagePalette(s, stage, palette, paired_palette ? palette_version.get() : nullptr, guest_memory_);
    // One draw can sample the same image signed and unsigned, and the two store
    // different texels. Signed images have no palette.
    const uint64_t key = uint64_t(palette.va | d.signed_channels) << 32 | v.identity;
    Tex& tx = textures_[key];
    if (tx.pending_upload != PendingImageUpload::None &&
        (ext_ || g_shader_hooks || cap_ || native_recording_ || draw_history_.Enabled() ||
         srv_history_ || FAILED(dev_->GetDeviceRemovedReason())))
        tx.pending_upload = PendingImageUpload::None;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (tx.pending_upload != PendingImageUpload::None && temp_recomp::ObservingConsumerInput())
        tx.pending_upload = PendingImageUpload::None;
#endif
    // A producer can supply a different reader on the retry. Reuse the
    // native texture only when its new input still supports the GPU route.
    const bool same = SameImage(tx,v) && (tx.pending_upload != PendingImageUpload::Decode ||
        CanDecodeImageOnGpu(v, palette.UploadColours()));
    // Exact palette knowledge outranks a combined content-hash match.
    const bool palette_changed=paired_palette&&tx.image_resource&&(!tx.image_resource->palette||!tx.image_resource->palette->Matches(bound_palette));
    if(!same&&!CreateImage(tx,v,key,palette.UploadColours(),allow_packed()))
        throw std::runtime_error("Native image allocation failed");
    // An address and a caller revision can both be reused in the same frame.
    // Only a proven live successor invalidates an existing direct upload.
    auto successor = same && tx.guest_backing.Reclaimed() ? CaptureDirectTextureBacking(v, guest_memory_) :
        temp_recomp::SampledTextureBacking{};
    const bool changed_generation = successor.HasLiveGeneration();
    if (same && tx.array_slice && !AllowsArraySampling()) {
        if (tx.image_resource) ExpandArrayImage(*tx.image_resource);
        else ExpandArraySlice(tx.res,tx.array_slice);
    }
    if (same && tx.packed_palette && !allow_packed()) {
        if (tx.image_resource) PromoteImageResource(*tx.image_resource, stages, stage);
        else PromotePackedPalette(tx.res, tx.fmt, tx.packed_palette, stages, stage);
    }
    const bool direct_guest_image = HasDirectGuestImageBytes(v, guest_memory_);
    const auto write_epoch = direct_guest_image ? DirtyEpoch(v.identity) : 0;
    const bool changed_write = write_epoch && write_epoch != tx.write_epoch;
    if(tx.UsageFrame()!=presents_+1 || !same || tx.upload_failed || tx.reused_sampled_state || changed_generation || changed_write || tx.palette!=palette.hash || tx.image_revision!=v.revision){
        const bool revised=tx.image_revision!=v.revision;
        bool refresh_backing = !same || revised;
        auto perf=PerfStart();
        const auto& generation = (changed_generation ? successor : tx.guest_backing).Generation();
        const bool prove_signature = generation && direct_guest_image &&
            temp_recomp::DirectImageSignatureReuse::Eligible(v);
        ImageSignature sig = prove_signature
            ? direct_image_signatures_.Read(v, generation, write_epoch, presents_ + 1,
                                             [&] { return DirtyEpoch(v.identity); })
            : v.reader ? v.reader->Signature(v) : ImageSignature{};
        ++g_perf.sigs;g_perf.sig_bytes+=sig.hashed_bytes;PerfAdd(g_perf.sig,perf);
        // Immutable full-content readers can recapture an unchanged image with
        // a new revision. Mutable/sampled readers still require that revision.
        sig.value^=(sig.complete_content?0:v.revision)^palette.hash;
        if(sig.value!=tx.sig || !same || tx.upload_failed || tx.reused_sampled_state || changed_generation || changed_write || (revised&&!sig.complete_content)||palette_changed){PerfScope upload{g_perf.texup};++g_perf.texups;g_perf.texup_bytes+=v.bytes.size();
            bool upload_same=same;
            // A published version is immutable even if a producer locks its
            // weak handle concurrently. Never test use_count to permit mutation.
            if (tx.image_resource || (same && (tx.encoded || tx.array_slice || (tx.packed_palette && (tx.palette != palette.hash || revised))))) {
                if (!CreateImage(tx,v,key,palette.UploadColours(),allow_packed()))
                    throw std::runtime_error("Native immutable image replacement failed");
                upload_same=false;
                refresh_backing = true;
            }
            try {
                if (!tx.encoded) UploadImage(tx,v,palette.UploadColours(),upload_same);
            } catch (...) {
                // A private upload can retry every mip in queue order on
                // the same allocation. Incomplete bytes never satisfy the cache,
                // even when the old signature matches.
                tx.upload_failed = true;
                if (tx.image_resource || ext_ || g_shader_hooks || cap_ || native_recording_ ||
                    draw_history_.Enabled() || srv_history_)
                    tx.pending_upload = PendingImageUpload::None;
                throw;
            }
            tx.upload_failed = false;
            if (changed_generation) tx.guest_backing = std::move(successor);
            tx.sig=sig.value;
        }
        if (refresh_backing) {
            const auto* guest = dynamic_cast<const temp_recomp::GuestImageBacking*>(v.reader);
            tx.inline_backing = guest ? guest->AllocationLifetime() : nullptr;
        }
        tx.SetUsageFrame(presents_+1);tx.palette=palette.hash;tx.image_revision=v.revision;
        tx.write_epoch = write_epoch;
    }
    if(v.reader&&v.reader->WantsResource()&&(!(d.flags&ImagePalette)||paired_palette)&&tx.levels==d.levels){
        if(!tx.image_resource||((d.flags&ImagePalette)&&(!tx.image_resource->palette||!tx.image_resource->palette->Matches(bound_palette)))){
            auto resource=std::make_shared<D3D12ImageResource>();
            image_resource_srvs_.Bind(resource->srv_attachment);
            resource->thread=GetCurrentThreadId();
            resource->res=tx.res;resource->description=d;resource->layout=v.layout_token;resource->levels=tx.levels;resource->format=tx.fmt;resource->signature={tx.sig,0,true};resource->palette=palette_version;
            resource->texture_identity = v.identity;
            resource->cache_key = key;
            resource->packed_palette = tx.packed_palette;
            resource->array_slice = tx.array_slice;
            resource->encoded = tx.encoded;
            resource->texture_frame = tx.UsageFrame();
            tx.image_resource=std::move(resource);
        }
        v.reader->PublishResource(tx.image_resource);
    }
    if (tx.encoded)
        return BindEncodedPalette(tx.encoded, v, stage, stages, AllowsArraySampling(), &tx.srv_source);
    if (tx.array_slice) {
        stages.info[stage].flags |= kTexArraySlice;
        if (tx.image_resource) RetainImageSlice(*tx.image_resource);
        else CurrentFrame().array_slices.push_back(tx.array_slice);
    }
    if (tx.guest_backing.Tracked())
        tx.guest_backing.CheckSource(guest_memory_.Matches(v.identity, v.bytes.data()), v.bytes.size());
    if (tx.array_slice) stages.sv[stage] = tx.array_slice->SamplingView();
    else FillImageView(tx.fmt, tx.levels, tx.packed_palette ? &*tx.packed_palette : nullptr, d, stages.sv[stage]);
    stages.sources[stage] = &tx.srv_source;
    if (d.shadow) info.shadow = d.shadow;
    return tx.res.Get();
}

// a texture in guest memory: made again when its layout changed, uploaded again when its bytes did
ID3D12Resource* D3D12Backend::BindGuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi,
                                               DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    StagePalette palette;
    ReadStagePalette(s, stage, d, palette, guest_memory_);
    const uint64_t key = uint64_t(palette.va) << 32 | d.data;
    Tex& tx = textures_[key];
    uint32_t total = TotalSize(d);
    bool same = SameTexture(tx, d);
    if (!same) {
        const HRESULT status = CreateTexture(tx, d, fi);
        if (FAILED(status)) {
            if (ext_) {
                if (tx.res) CurrentFrame().garbage.push_back(tx.res);
                textures_.erase(key);
                LOG_FIRST(8, "d3d12: %ux%u texture %08X format %X not made, hr %08lX, the stages it is on read nothing",
                    d.width, d.height, d.data, d.format, static_cast<unsigned long>(status));
                return nullptr;
            }
            if (!tx.res) textures_.erase(key);
            CheckD3D12Init(status, "guest texture creation");
            throw std::runtime_error("Native guest texture unavailable");
        }
    }
    // Explicit writes invalidate the upload immediately. Ordinary byte
    // sampling remains bounded to a frame when nothing has been marked.
    const auto write_epoch = DirtyEpoch(d.data);
    const bool changed_write = write_epoch != tx.write_epoch;
    if (tx.UsageFrame() != presents_ + 1 || !same || changed_write || tx.palette != palette.hash) {
        const uint8_t* p = guest_memory_.Map(d.data);
        auto perf_t = PerfStart();
        uint64_t sig = MemSig(p, total) ^ write_epoch ^ palette.hash;
        PerfAdd(g_perf.sig, perf_t);
        if (sig != tx.sig || !same || changed_write) {
            PerfScope perf_up{g_perf.texup};
            g_perf.texups++;
            g_perf.texup_bytes += total;
            try {
                UploadTexture(tx, d, fi, p, palette.present ? palette.colours : nullptr, same);
            } catch (...) {
                tx.upload_failed = true;
                throw;
            }
            tx.sig = sig;
        }
        tx.SetUsageFrame(presents_ + 1);
        tx.palette = palette.hash;
        tx.write_epoch = write_epoch;
    }
    FillTextureView(tx, d, stages.sv[stage]);
    stages.sources[stage]=&tx.srv_source;
    if (fi.depth) info.shadow = ShadowDepthKind(d.format);
    if (ext_) ext_->Sampled(d, nullptr, tx.flags, info);
    return tx.res.Get();
}

ID3D12Resource* D3D12Backend::BindTexture(const State& s, int stage, DrawTextures& stages) {
    TexInfo& info = stages.info[stage];
    if(ImageBound(s.images[size_t(stage)]))return BindImage(s,stage,s.images[size_t(stage)],stages);
    if(!UsesSourceStateTables()&&s.textures[size_t(stage)])
        throw std::invalid_argument("Native texture binding requires a captured image");
    TextureDesc d;
    uint32_t header = s.textures[size_t(stage)];
    if (!header) return nullptr;
    if (!DescribeGuestTexture(header, d)) {
        LOG_FIRST(8, "d3d12: stage %d texture %08X is no texture or surface (common %08X), the stage reads nothing", stage,
                  header, guest_memory_.Read32(header));
        return nullptr;
    }
    const FormatInfo& fi = Format(d.format);
    info.kind = TextureKind(d);
    info.rect = d.linear;

    // rendered by the GPU: sample the target itself; DXT data loaded over a target's memory is not it
    uint64_t alt = 0;
    bool box = true;
    if (ext_) ext_->Sample(d.data, fi.depth, stage, alt, stages.k[stage], box);
    auto tit = targets_.find(SizedTargetKey(d.data, fi.depth, d.width, d.height) | alt);
    if (tit != targets_.end() && !d.cube && d.depth == 1 && !fi.compressed &&
        !TargetBackingReclaimed(tit->second)) {
        // a texture loaded where a target lived shares its address: named, since it reads the target
        static std::unordered_set<uint32_t> named;
        if (TargetStale(d.data) && named.insert(d.data).second) {
            LOG_FIRST(32, "d3d12: texture %08X (format %X, %ux%u) reads target %08X (%ux%u), not drawn to for over %llu frames",
                      d.data, d.format, d.width, d.height, tit->second.data, tit->second.gw, tit->second.gh,
                      (unsigned long long)kStaleFrames);
        }
        return BindTargetTexture(s, stage, d, tit->second, box, stages);
    }
    return BindGuestTexture(s, stage, d, fi, stages);
}

D3D12_SAMPLER_DESC StageSampler(const State& s, int i, const DrawTextures& stages, bool clamp, uint32_t aniso) {
    return NativeStageSampler(s.samplers[size_t(i)], stages.info[i].shadow != 0,
                              stages.sv[i].Texture2D.MipLevels, clamp, aniso);
}

bool D3D12Backend::RecordedStateMode(bool enabled) {
    recorded_state_ = enabled && bool(sampler_source_);
    return recorded_state_;
}
void D3D12Backend::StateCaptured(const State& s, const StateChanges& changes) {
    if (sampler_source_) sampler_source_->Capture(s, &changes, source_samplers_);
}

uint32_t D3D12Backend::EnsureStageSamplers(const State& s, const DrawTextures& stages, bool clamp) {
    if (sampler_source_ && !recorded_state_) sampler_source_->Capture(s, nullptr, source_samplers_);
    const auto& samplers = sampler_source_ ? source_samplers_ : s.samplers;
    std::array<uint32_t,4> levels;
    uint32_t shadows=0;
    for(unsigned i=0;i<4;++i){levels[i]=stages.sv[i].Texture2D.MipLevels;if(stages.info[i].shadow)shadows|=1u<<i;}
    const uint32_t aniso = host_bindings_.anisotropy;
    uint32_t base;
    if(reuse_sampler_tables_&&sampler_table_.Find(samplers,levels,shadows,clamp,aniso,base)){if(diag::Perf())++g_perf.sampler_table_hits;return base;}
    if(diag::Perf())++g_perf.sampler_table_misses;
    StageSamplerDescriptors sd;
    for(unsigned i=0;i<4;++i)sd[i]=NativeStageSampler(samplers[i],(shadows&(1u<<i))!=0,levels[i],clamp,aniso);
    const StageSamplerKey::View key{sd, Hash(sd.data(), sizeof(sd))};
    auto it = samplers_.find(key);
    if(it!=samplers_.end())base=it->second;
    else{
        base=AllocSamplerTable();
        for(unsigned i=0;i<4;++i)dev_->CreateSampler(&sd[i],sampler_pages_.Cpu(base+i));
        samplers_.try_emplace(StageSamplerKey(key), base);
    }
    if(reuse_sampler_tables_)sampler_table_.Remember(samplers,levels,shadows,clamp,aniso,base);
    return base;
}

constexpr uint32_t kQuadVertices = 6;  // a quad drawn as two triangles

DrawShaders ClassifyShaders(const State& s, const Assembled& a, uint32_t count, bool depth_enabled,const FixedVertexControls* controls=nullptr) {
    DrawShaders sh;
    // a shader made from a declaration alone (no program) is the fixed function pipeline on those inputs
    sh.prog = UsesProgrammableVertexShader(s);
    // up to a quad with no depth test: it may be a pass over the whole target, see QuadHlsl
    sh.quad = a.topology==Topology::Triangles && count <= kQuadVertices && !depth_enabled;
    sh.fixed_transform = !sh.prog && !a.pretransformed;
    if (!sh.prog) sh.fk = MakeFixedKey(s,controls?*controls:s.fixed_vertex);
    return sh;
}

// the program's hash is cached in the guest shader object
void EnsureProgramHash(const State& s) {
    if(HasNativeVertexProgram(s))return;
    if (!s.vs->hash) s.vs->hash = Hash(s.vs->program.data(), s.vs->program.size() * 4) | 1;
}

// vertex shader cache key salts
constexpr uint64_t kDeclarationSalt = 0x10000;    // fixed function seed, above the 16 bit register mask
constexpr uint64_t kPretransformedSalt = 0x5A5A;  // screen space fixed function vertices, apart from untransformed
constexpr uint64_t kQuadSalt = 0xC3C30000;        // the QuadHlsl variant, apart from the plain shader

bool UsesF24RhwPosition(const State& s, const Assembled& a) {
    return a.pretransformed && ((s.vs_handle & 1) == 0 || !UsesProgrammableVertexShader(s));
}

bool UsesF24IntegerPosition(const State& s, const Assembled& a) {
    return UsesF24RhwPosition(s, a) && !a.native_fetch && (a.regs & 1) &&
        a.elements[0].format == DXGI_FORMAT_R32G32B32A32_FLOAT && !(a.decode & 15);
}

uint64_t VertexKey(const State& s, const Assembled& a, const DrawShaders& sh) {
    uint64_t seed = a.regs | kDeclarationSalt;
    if (sh.prog) seed = (HasNativeVertexProgram(s)?s.vs->native_program->Key():s.vs->hash) ^ a.regs;
    else if (HasNativeVertexLayout(s)) {
        // The fixed shader consumes assembled registers/decoding and fixed state,
        // not the source handle or the layout object's allocation address.
        static constexpr char domain[] = "native-fixed-vertex-v1";
        seed = HashFixed<sizeof(domain) - 1>(domain, seed);
    } else seed = HashFixed<sizeof(s.vs_handle)>(&s.vs_handle, seed);
    if (sh.bounded_bank) {
        static constexpr char domain[] = "native-bounded-relative-constants-v1";
        seed = HashFixed<sizeof(domain) - 1>(domain, seed);
    } else if(sh.vc_layout){static constexpr char domain[]="native-dense-constants-v1";seed=HashFixed<sizeof(domain) - 1>(domain, seed);}
    uint64_t vkey = HashFixed<sizeof(a.decode)>(&a.decode, seed);
    if(a.native_fetch){static constexpr char domain[]="native-packed-vertex-fetch-v1";vkey=HashFixed<sizeof(domain) - 1>(domain, vkey);for(unsigned r=0;r<16;++r)if(a.regs>>r&1)vkey=HashFixed<sizeof(a.elements[r].format)>(&a.elements[r].format, vkey);}
    if (!sh.prog && a.pretransformed) vkey ^= kPretransformedSalt;
    if (sh.quad) vkey ^= kQuadSalt;
    if (sh.f24) vkey ^= UsesF24IntegerPosition(s, a) ? 0x4632345241575248ull :
        UsesF24RhwPosition(s, a) ? 0x463234524857504full : 0x4632345641525949ull;
    if (!sh.prog) vkey = HashFixed<sizeof(sh.fk)>(&sh.fk, vkey);
    return vkey;
}

std::string VertexHlsl(const State& s, const Assembled& a, const DrawShaders& sh) {
    if (sh.prog) {
        if (sh.bounded_bank)
            return BoundedVertexProgramHlsl(*s.vs->native_program, *sh.bounded_bank, a.regs, a.decode, CanonicalVertexInputs());
        if(sh.vc_layout)return PackedVertexProgramHlsl(*s.vs->native_program,*sh.vc_layout,a.regs,a.decode,CanonicalVertexInputs());
        if(HasNativeVertexProgram(s))return CanonicalVertexInputs() ? CanonicalVertexProgramHlsl(*s.vs->native_program,a.regs,a.decode) : VertexProgramHlsl(*s.vs->native_program,a.regs,a.decode);
        return VertexProgramHlsl(s.vs->program, a.regs, a.decode);
    }
    return FixedVertexHlsl(a.regs, a.pretransformed, a.decode, sh.fk);
}

static std::string DrawVertexShaderSource(const State& s, const Assembled& a, const DrawShaders& sh) {
    std::string src = VertexHlsl(s, a, sh);
    if(sh.quad)src=QuadHlsl(std::move(src));
    if (sh.f24) {
        using Mode = temp_recomp::F24VertexDepth;
        src = temp_recomp::F24VertexShader(std::move(src), sh.f24_rhw ? Mode::NormalizedRhw :
            sh.prog ? Mode::ProgramWindowZ : Mode::ProjectedClipZ, UsesF24IntegerPosition(s, a), a.regs);
    }
    if(a.native_fetch){std::array<VertexFormat,16>formats{};for(unsigned r=0;r<16;++r)if(a.regs>>r&1)formats[r]=VertexFormat(a.elements[r].format);src=temp_recomp::WrapNativeVertexFetchHlsl(std::move(src),a.regs,formats);}
    return src;
}

void D3D12Backend::PrepareQueuedVertexShader(const State& s, const temp_recomp::GeometryRecord& geometry,
                                              uint32_t count) noexcept {
    const bool exact_draw = QueuedDrawPreparationEnabled();
    if (exact_draw && !cold_vertex_shader_seen_.load(std::memory_order_relaxed)) return;
    if ((!exact_draw && queued_vertex_count_ == queued_vertex_keys_.size()) || ext_ || g_shader_hooks ||
        shader_prepare_stopped_.load(std::memory_order_acquire)) return;
    const auto resource = geometry.Resource();
    const auto* native = dynamic_cast<const D3D12GeometryResource*>(resource.get());
    if (resource && (!native || native->owner != this || !native->Valid())) return;
    PrepareQueuedShape(s, native ? native->Storage().Shape() : geometry.View(), count, exact_draw);
}

void D3D12Backend::PrepareQueuedDrawShader(const State& s, uint32_t prim, uint32_t count,
                                          const VertexBuffer* host_stream0) noexcept {
    if (!cold_vertex_shader_seen_.load(std::memory_order_relaxed)) return;
    Assembled shape;
    if (DescribeQueuedShaderInputs(s, prim, count, host_stream0, shape))
        PrepareQueuedShape(s, shape, count, true);
}

void D3D12Backend::PrepareQueuedShape(const State& s, const Assembled& shape, uint32_t count, bool exact_draw) noexcept {
    if (!shape.regs || !shape.vertex_count || ext_ || g_shader_hooks ||
        shader_prepare_stopped_.load(std::memory_order_acquire)) return;
    if (UsesProgrammableVertexShader(s) ? !HasNativeVertexProgram(s) : (!exact_draw && !HasNativeVertexLayout(s))) return;
    try {
        auto shader = ClassifyShaders(s, shape, count, s.pipeline.depth_enabled != 0);
        if (HasNativeVertexProgram(s)) {
            const auto* layout = s.vs->native_program->ConstantLayout();
            if (layout && layout->Packed()) shader.vc_layout = layout;
        }
        shader.f24 = s.pipeline.depth_enabled && DepthStorage(s.zs) == DXGI_FORMAT_R32G8X24_TYPELESS;
        const auto key = VertexKey(s, shape, shader);
        if (resolved_vertex_shaders_[VertexShaderWord(key)].load(std::memory_order_relaxed) & VertexShaderMask(key)) return;
        if (exact_draw) {
            if (exact_vertex_offers_.Includes(key)) return;
        } else {
            const auto end = queued_vertex_keys_.begin() + queued_vertex_count_;
            if (std::find(queued_vertex_keys_.begin(), end, key) != end) return;
            queued_vertex_keys_[queued_vertex_count_++] = key;
        }
        if (auto* preparer = StartShaderPreparation();
            preparer && preparer->Offer(DrawVertexShaderSource(s, shape, shader), "main", "vs_5_0") && exact_draw)
            exact_vertex_offers_.Insert(key);
    } catch (...) {
        // Optional source preparation may fail. The render worker still
        // validates and compiles the required shader on the ordinary path.
    }
}

// sets sh.vh and sh.vs_code, compiling the shader on a cache miss
void D3D12Backend::EnsureVertexShader(const State& s, const Assembled& a, DrawShaders& sh) {
    if (const auto* entry = shader_bytecode_.FindVariant(sh.vkey)) {
        const auto& [source_hash,compiled] = *entry;
        sh.vs_code = compiled.code.Get();
        sh.vs_dc_reads = compiled.dc_reads;sh.vs_texture_tables=compiled.texture_tables;sh.vs_vertex_constants=compiled.vertex_constants;
        sh.vh = source_hash;
        return;
    }
    const auto src = DrawVertexShaderSource(s, a, sh);
    if (sh.f24 && std::getenv("TEMP_RECOMP_TRACE_VIEW"))
        LOGI("F24 vertex source: guest program %u, RHW layout %u, integer position %u",
             unsigned(sh.prog), unsigned(UsesF24RhwPosition(s, a)), unsigned(UsesF24IntegerPosition(s, a)));
    sh.vs_code = Compile(src, "main", "vs_5_0", sh.vh);
    const auto* stored = shader_bytecode_.BindVariant(sh.vkey, sh.vh);
    if (!stored) return;
    sh.vs_dc_reads = stored->second.dc_reads;sh.vs_texture_tables=stored->second.texture_tables;sh.vs_vertex_constants=stored->second.vertex_constants;
    if (sh.vs_code && QueuedVertexShaderGeneration())
        resolved_vertex_shaders_[VertexShaderWord(sh.vkey)].fetch_or(VertexShaderMask(sh.vkey), std::memory_order_relaxed);
}

template<bool Timed>
bool D3D12Backend::BindStageTexturesAndTargets(const State& s, DrawTextures& stages, bool targets_validated) {
    using Clock = temp_recomp::StaticDiagnosticClock<PerfClock, Timed>;
    auto perf_t = Clock::Start();
    Target* const rt = bound_rt_;
    Target* const ds = bound_ds_;
    const auto target_frame = frame_;
    draw_rt_ = rt;
    draw_ds_ = ds;
    const auto sampled=SampledImageStages(s);
    for (int i = 0; i < 4; i++) {
        if (sampled >> i & 1) {
            stages.res[i] = BindTexture(s, i, stages);
            const auto& sampler = s.samplers[i];
            const bool u = sampler.address_u == SamplerAddress::ClampWithBorder;
            const bool v = sampler.address_v == SamplerAddress::ClampWithBorder;
            const bool w = sampler.address_w == SamplerAddress::ClampWithBorder;
            auto& texture = stages.info[i];
            if (const auto blur = sampler.flags & (kSamplerQuincunx | kSamplerGaussian);
                blur && texture.kind == kTex2D && !texture.shadow && (!host_bindings_.xbox_blur || *host_bindings_.xbox_blur)) {
                if (sampler.address_u == SamplerAddress::ClampWithBorder || sampler.address_v == SamplerAddress::ClampWithBorder)
                    throw std::invalid_argument("Unsupported blur filter for clamp with border");
                // Its taps replace the averaging an upscaled target's pass would do.
                texture.flags &= uint8_t(~kTexWide);
                texture.flags |= blur & kSamplerQuincunx ? kTexQuincunx : kTexGaussian;
            }
            if ((texture.flags & kTexWide) && stages.shrink[i] && stages.res[i] == stages.shrink[i]->res.Get())
                stages.res[i] = ShrunkSource(*stages.shrink[i], i, stages);
            const auto spatial = sampler.flags & kSamplerSpatialLinear;
            if ((u || v || (w && texture.kind == kTex3D)) && stages.res[i]) {
                if (sampler.max_anisotropy > 1 || (spatial && (spatial != kSamplerSpatialLinear ||
                    texture.kind != kTex2D || texture.shadow || (texture.flags & kTexWide))))
                    throw std::invalid_argument("Unsupported texture filter for clamp with border");
                if (spatial == kSamplerSpatialLinear) {
                    if (u) texture.flags |= kTexClampWithBorderU;
                    if (v) texture.flags |= kTexClampWithBorderV;
                }
            }
        } else {
            unused_image_bindings_+=ImageBound(s.images[size_t(i)])||s.textures[size_t(i)];
            stages.res[i]=nullptr;
        }
    }
    Clock::Add(g_perf.bind, perf_t);
    // Texture work can unbind the targets, change their resource states,
    // or complete work on another command list. Preserve the full lookup
    // for invalidated bindings, extensions and any target still missing.
    if constexpr (!Timed) {
        if (!ext_ && !pipeline_source_ && !s.rt.header && !s.zs.header &&
            frame_ == target_frame && rt == bound_rt_ && ds == bound_ds_) {
            const auto matches = [](const Target* target, const SurfaceDescription& surface) {
                return target && !TargetBackingReclaimed(*target) && target->data == surface.identity &&
                    target->gw == surface.width && target->gh == surface.height;
            };
            const bool colour_ready = rt ? matches(rt, s.rt.native) : !SurfaceDescribed(s.rt.native);
            const bool depth_ready = ds ? matches(ds, s.zs.native) :
                (!(s.pipeline.depth_enabled || s.pipeline.stencil_enabled) || !SurfaceDescribed(s.zs.native));
            if (colour_ready && depth_ready) {
                if (rt) CaptureTargetBacking(*rt, s.rt);
                if (ds) CaptureTargetBacking(*ds, s.zs);
                // Repeat CPU backing observation and real transitions, even
                // when texture feedback left the same target objects bound.
                return BindResolvedTargets(s, rt, ds);
            }
        }
    }
    return BindTargets(s, targets_validated);
}

constexpr uint64_t kPixelKeySalt = 0x9E3779B97F4A7C15ull;

std::string DrawPixelShaderSource(const PixelKey& key, const DrawShaders& draw,
                                  const PixelCombinerProgram* native, const FixedPixelProgram* fixed,
                                  temp_recomp::XboxPixelArithmetic arithmetic = temp_recomp::XboxPixelArithmetic::Legacy) {
    auto hlsl = PixelHlsl(key, native, fixed, arithmetic);
    if (draw.f24) return temp_recomp::F24PixelShader(std::move(hlsl), draw.f24_bias);
    return hlsl;
}

// sets sh.ph and sh.ps_code, compiling the shader on a cache miss
void D3D12Backend::EnsurePixelShader(const PixelKey& pk, DrawShaders& sh, const PixelCombinerProgram* native, const FixedPixelProgram* fixed) {
    // pixel shaders share the map with vertex shaders, the salt keeps their keys apart
    if (const auto* entry = shader_bytecode_.FindVariant(sh.pkey ^ kPixelKeySalt)) {
        const auto& [source_hash,compiled] = *entry;
        sh.ps_code = compiled.code.Get();
        sh.ps_dc_reads = compiled.dc_reads;sh.ps_texture_tables=compiled.texture_tables;sh.ps_vertex_constants=compiled.vertex_constants;
        sh.ph = source_hash;
        return;
    }
    if(fixed)LOG_FIRST(1,"native fixed pixel stages: first shader consumed");
    sh.ps_code = Compile(DrawPixelShaderSource(pk, sh, native, fixed, PixelArithmetic()), "main", "ps_5_0", sh.ph);
    const auto* stored = shader_bytecode_.BindVariant(sh.pkey ^ kPixelKeySalt, sh.ph);
    if (!stored) return;
    sh.ps_dc_reads = stored->second.dc_reads;sh.ps_texture_tables=stored->second.texture_tables;sh.ps_vertex_constants=stored->second.vertex_constants;
}

void D3D12Backend::BuildPipelineKey(const State& s, const Assembled& a, uint64_t vh, uint64_t ph, PsoKey& k) {
    const PipelineState& p = Pipeline(s);
    // Explicit source raster origins identify source-pixel line coverage.
    const bool scaled_line = a.topology == Topology::Lines && bound_rt_ &&
        (s.ss_offset_x != 0 || s.ss_offset_y != 0) && temp_recomp::HasScaledLineBlend(p) &&
        !UsesProgrammableVertexShader(s) && (bound_rt_->w > bound_rt_->gw || bound_rt_->h > bound_rt_->gh);
    temp_recomp::D3D12DrawPipelineTargets targets;
    if (bound_rt_) {
        targets.has_color = true;
        targets.color_format = signed_draw_ ? kSignedBlendFormat : bound_rt_->fmt;
    }
    if (bound_ds_) {
        targets.has_depth = true;
        targets.depth_storage = bound_ds_->depth_storage;
        targets.depth_width = bound_ds_->w;
        targets.depth_guest_width = bound_ds_->gw;
    }
    const bool f24_integer_position = targets.depth_storage == DXGI_FORMAT_R32G8X24_TYPELESS &&
        p.depth_enabled && UsesF24IntegerPosition(s, a);
    temp_recomp::BuildD3D12DrawPipelineKey(p, a, vh, ph, targets, scaled_line, f24_integer_position, k);
}

// alpha test off: compare always, in Cmp() minus 1 terms like the enabled test
constexpr float kAlphaTestAlways = float(D3D12_COMPARISON_FUNC_ALWAYS - 1);

// table mode none under a vertex program: oFog is the blend factor, passed on as linear fog from 1 to 0
void FillFogConstants(const FragmentState& fragment, bool vertex_program, DrawConstants& c) {
    const auto& fog = fragment.fog;
    if (!fog.enabled) return;
    if(fragment.fog_equation!=FogEquation::ApiParameters){
        const auto equation=uint32_t(fragment.fog_equation),input=uint32_t(fragment.fog_input);
        if(equation>6||input>4)throw std::invalid_argument("Invalid native fog evaluation");
        std::memcpy(c.fog,&fog.start,sizeof(float)*3);
        // API modes convert from uint32 to nonnegative floats. Negative tags
        // therefore cannot collide with an unknown original API mode.
        c.fog[3]=-float(equation+input*8);return;
    }
    if (vertex_program && fog.mode == FogMode::VertexFactor) {
        c.fog[0] = 1.0f;
        c.fog[1] = 0.0f;
        c.fog[2] = 0.0f;
        c.fog[3] = float(FogMode::Linear);
        return;
    }
    // Preserve payload bits, including signaling NaNs, until shader arithmetic.
    std::memcpy(c.fog, &fog.start, sizeof(float) * 3);
    c.fog[3] = float(uint32_t(fog.mode));
}

void FillSurfaceConstants(const State& s, const FragmentState& fragment, GuestExtent size, DrawConstants& c) {
    c.surf[0] = float(size.w);
    c.surf[1] = float(size.h);
    c.surf[2] = 1.0f / s.zscale;
    std::copy(fragment.fog.color.begin(), fragment.fog.color.end(), c.fog_color);
    c.misc[0] = float(fragment.alpha_reference_unorm8 & 0xFF);
    c.misc[1] = fragment.alpha_test_enabled ? float(uint32_t(fragment.alpha_compare)) : kAlphaTestAlways;
    c.misc[2] = float(uint32_t(fragment.shadow_compare));
    c.misc[3] = fragment.specular_enabled ? 1.0f : 0.0f;
    const bool explicit_final=s.ps&&s.ps->native_combiner&&s.ps->native_combiner->Description().final.enabled;
    if(!explicit_final&&fragment.fog_final!=FogFinal::Inherit){
        if(fragment.fog_final>FogFinal::FogDiffuseSpecular)throw std::invalid_argument("Invalid native fog final blend");
        c.misc[3]=-float(uint32_t(fragment.fog_final));
    }
}

void FillCombinerConstants(const State& s, const FragmentState& fragment, DrawConstants& c,
                           bool skip_colors) {
    if (!skip_colors) {
        for (int i = 0; i < 8; ++i) {
            Color(s.controls.combiner.c0[i], c.pc[i * 2]);
            Color(s.controls.combiner.c1[i], c.pc[i * 2 + 1]);
        }
        Color(s.controls.combiner.final0, c.pc[16]);
        Color(s.controls.combiner.final1, c.pc[17]);
    }
    std::copy(fragment.texture_factor.begin(), fragment.texture_factor.end(), c.tfactor);
    std::memcpy(c.native_eye,s.psc[0].data(),12);c.native_eye[3]=0;
}

constexpr float kGlowBoxTexels = 3.0f;  // console texels across the box each wide tap averages

void D3D12Backend::FillTexelConstants(int i, uint32_t width,uint32_t height, const DrawTextures& stages, DrawConstants& c) {
    // Rectangle coordinates address original texels. A native target can retain
    // a smaller view of the same allocation than the bound texture header.
    // Normalize against that retained view, not the allocation/header extent.
    if(stages.rt[i]&&(stages.info[i].rect&kTexRect)){width=stages.target_extent[i][0];height=stages.target_extent[i][1];}
    if (stages.info[i].shadow == kF24ShadowDepth) {
        const float dx = stages.f24_x_padding[i];
        const float full_width = float(width) + 2 * dx;
        if (stages.info[i].rect & kTexRect) {
            c.texsize[i][0] = 1.0f / full_width;
            c.texsize[i][1] = 1.0f / float(height);
        } else {
            c.texsize[i][0] = float(width) / full_width;
            c.texsize[i][1] = 1.0f;
        }
        if (stages.rt[i]) {
            const float half_texel = 0.5f / stages.k[i];
            c.texsize[i][2] = (dx - half_texel) / full_width;
            c.texsize[i][3] = -half_texel / float(height);
        }
        return;
    }
    c.texsize[i][0] = float(width);
    c.texsize[i][1] = float(height);
    // the console samples pixels at integer positions, D3D12 half a pixel on: targets are read half a texel back
    if (!stages.rt[i]) return;
    float k = stages.k[i];
    c.texsize[i][2] = -0.5f / (float(width) * k);
    c.texsize[i][3] = -0.5f / (float(height) * k);
    // a 3 console texel box per tap keeps the console chain's glow width and brightness
    if (stages.wide[i] > 0) {
        // over the console pixel average, three taps a console texel apart cover the box exactly
        float n = stages.averaged[i] ? kGlowBoxTexels : std::ceil(kGlowBoxTexels * stages.wide[i] * 0.5f);
        c.spread[i][0] = kGlowBoxTexels / (n * float(width) * k);
        c.spread[i][1] = kGlowBoxTexels / (n * float(height) * k);
        c.spread[i][2] = n;
    }
}

void D3D12Backend::FillTextureConstants(const State& s, const FragmentState& fragment, const DrawTextures& stages,
                                         DrawConstants& c, uint32_t observable_bytes) {
    for (int i = 0; i < 4; i++) {
        TextureDesc d;
        if(ImageBound(s.images[size_t(i)])){const auto&info=s.images[size_t(i)].description;FillTexelConstants(i,info.width,info.height,stages,c);}
        else if (s.textures[size_t(i)] && DescribeGuestTexture(s.textures[size_t(i)], d)) FillTexelConstants(i,d.width,d.height,stages,c);
    }
    temp_recomp::FillBumpConstants(fragment, c, observable_bytes);
}

void MatMul(const float* x, const float* y, float* o) {
    for (int r = 0; r < 4; r++) {
        for (int col = 0; col < 4; col++) {
            o[r * 4 + col] = x[r * 4] * y[col] + x[r * 4 + 1] * y[4 + col] + x[r * 4 + 2] * y[8 + col] +
                             x[r * 4 + 3] * y[12 + col];
        }
    }
}

// HLSL mul(row vector, matrix) with column major packing wants the transpose
void Transpose(const float* m, float* o) {
    for (int r = 0; r < 4; r++) {
        for (int col = 0; col < 4; col++) o[col * 4 + r] = m[r * 4 + col];
    }
}

void InverseTranspose3x3(const float* wv, float* n) {
    float det = wv[0] * (wv[5] * wv[10] - wv[6] * wv[9]) - wv[1] * (wv[4] * wv[10] - wv[6] * wv[8]) +
                wv[2] * (wv[4] * wv[9] - wv[5] * wv[8]);
    float id = det != 0 ? 1.0f / det : 0.0f;
    for (int r = 0; r < 3; r++) {
        for (int col = 0; col < 3; col++) {
            int r1 = (r + 1) % 3;
            int r2 = (r + 2) % 3;
            int c1 = (col + 1) % 3;
            int c2 = (col + 2) % 3;
            n[r * 4 + col] = (wv[r1 * 4 + c1] * wv[r2 * 4 + c2] - wv[r1 * 4 + c2] * wv[r2 * 4 + c1]) * id;
        }
    }
}

void FillTransformConstants(const State& s, GuestExtent size, DrawConstants& c,
                            uint32_t observable_bytes = sizeof(DrawConstants), bool blend = false) {
    uint32_t gw = size.w;
    uint32_t gh = size.h;
    // world, view, projection, then the viewport inside the target
    float wv[16];
    float wvp[16];
    MatMul(s.transforms.world[0].data(), s.transforms.view.data(), wv);
    MatMul(wv, s.transforms.projection.data(), wvp);
    const auto& v = s.viewport;
    float sx = float(v.w) / gw;
    float sy = float(v.h) / gh;
    float ox = (2.0f * (v.x + size.dx + s.ss_offset_x) + v.w) / gw - 1;
    float oy = 1 - (2.0f * (v.y + s.ss_offset_y) + v.h) / gh;
    float vpm[16] = {sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, v.max_z - v.min_z, 0, ox, oy, v.min_z, 1};
    float full[16];
    MatMul(wvp, vpm, full);
    Transpose(full, c.wvp);
    if (observable_bytes > offsetof(DrawConstants, wv)) Transpose(wv, c.wv);
    // normals take the inverse transpose of the upper 3x3
    float n[16] = {};
    InverseTranspose3x3(wv, n);
    Transpose(n, c.wvn);
    if (observable_bytes > offsetof(DrawConstants, tm))
        for (int t = 0; t < 4; t++) Transpose(s.transforms.texture[size_t(t)].data(), c.tm[t]);
    if (!blend || observable_bytes <= offsetof(DrawConstants, wvb)) return;
    // Vertex blending: each world matrix with the view, its normal matrix, then projection and viewport once
    for (size_t m = 1; m < 4; m++) {
        float bwv[16];
        float bn[16] = {};
        MatMul(s.transforms.world[m].data(), s.transforms.view.data(), bwv);
        InverseTranspose3x3(bwv, bn);
        Transpose(bwv, c.wvb[m - 1]);
        Transpose(bn, c.wvnb[m - 1]);
    }
    float pv[16];
    MatMul(s.transforms.projection.data(), vpm, pv);
    Transpose(pv, c.pv);
}

void LightToView(const Light& light, const float* vm, float (&o)[7][4]) {
    for (int j=0;j<4;++j) {o[0][j]=light.diffuse[j];o[1][j]=light.specular[j];o[2][j]=light.ambient[j];}
    const float* pos=light.position.data();const float* dir=light.direction.data();
    for(int j=0;j<3;++j) {
        o[3][j]=pos[0]*vm[j]+pos[1]*vm[4+j]+pos[2]*vm[8+j]+vm[12+j];
        o[4][j]=dir[0]*vm[j]+dir[1]*vm[4+j]+dir[2]*vm[8+j];
    }
    o[3][3]=light.range;o[4][3]=light.falloff;
    o[5][0]=light.attenuation[0];o[5][1]=light.attenuation[1];o[5][2]=light.attenuation[2];
    o[6][0]=std::cos(light.theta*.5f);o[6][1]=std::cos(light.phi*.5f);
}

void FillLightConstants(const State& s,const FixedVertexControls& controls, const FixedKey& fk, DrawConstants& c) {
    std::memcpy(c.mat, &s.material, sizeof(float) * 16);
    c.mat[4][0] = s.material.power;
    std::copy(controls.ambient.begin(),controls.ambient.end(),c.amb);
    // lights to view space
    const float* vm = s.transforms.view.data();
    for (int i = 0; i < 8; i++) {
        if (!((fk.types >> (i * 2)) & 3)) continue;
        LightToView(s.lights[size_t(i)], vm, c.lt[i]);
    }
}

void D3D12Backend::UploadConstants(const State& s, const DrawShaders& sh, const PsoKey& k, const DrawTextures& stages,
                                   GuestExtent size, DrawConstants& c, bool reuse_vertex_upload) {
    const auto vc_bytes=sh.vc_layout?sh.vc_layout->Bytes():unsigned(sizeof(s.vsc));
    // Only VS/PS are bound on this path. Scaled lines add a GS and retain the
    // reference upload. Missing/stripped reflection is always treated as used.
    bool unused=!full_vertex_constant_reference_&&
        !sh.vs_vertex_constants&&!sh.ps_vertex_constants&&!k.scaled_line&&
        !ext_&&!g_shader_hooks&&!cap_&&!native_recording_&&!draw_history_.Enabled();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    unused=unused&&!temp_recomp::ObservingConsumerInput();
#endif
    Alloc vc{};
    if (!unused && reuse_vertex_upload) {
        auto& batch = *strip_batches_;
        std::span<const std::byte> bytes = std::as_bytes(std::span(s.vsc));
        if (sh.vc_layout) {
            sh.vc_layout->Copy(batch.vertex_bytes.data(), s.vsc.data());
            bytes = std::as_bytes(std::span(batch.vertex_bytes)).first(vc_bytes);
        }
        vc.gpu = batch.vertex_constants.Find(bytes);
        if (!vc.gpu) {
            vc = Upload(vc_bytes, 256);
            std::memcpy(vc.cpu, bytes.data(), vc_bytes);
            batch.vertex_constants.Remember(bytes, vc.gpu);
        }
    } else if (!unused) {
        constexpr unsigned maximum_queued_constant_bytes = 512;
        bool allow_queued = sh.vc_layout && sh.vc_layout->Vectors() &&
            (sh.bounded_bank || vc_bytes <= maximum_queued_constant_bytes) &&
            HasNativeVertexProgram(s) && !k.scaled_line && !ext_ && !g_shader_hooks && !cap_ &&
            !native_recording_ && !draw_history_.Enabled() && !srv_history_;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        allow_queued = allow_queued && !temp_recomp::ObservingConsumerInput();
#endif
        const auto version = allow_queued ? temp_recomp::ScopedQueuedBank::Read(&s.vsc) : temp_recomp::QueuedBankVersion{};
        const bool reusable_whole_bank = vc_bytes == sizeof(s.vsc) && !sh.vc_layout &&
            !full_vertex_constant_reference_ && HasNativeVertexProgram(s) &&
            !k.scaled_line && !ext_ && !g_shader_hooks && !cap_ && !native_recording_ &&
            !draw_history_.Enabled() && !srv_history_;
        bool allow_whole = reusable_whole_bank;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        allow_whole = allow_whole && !temp_recomp::ObservingConsumerInput();
#endif
        const auto whole_version = allow_whole ? temp_recomp::ScopedQueuedBank::Read(&s.vsc)
                                               : temp_recomp::QueuedBankVersion{};
        if (version) {
            const auto* program = s.vs->native_program.get();
            vc.gpu = sh.bounded_bank ? queued_vertex_upload_.FindBoundedBank(version, program)
                                     : queued_vertex_upload_.Find(version, program, sh.vc_layout);
        }
        if (whole_version) vc.gpu = queued_vertex_upload_.FindWholeBank(whole_version);
        if (!vc.gpu) {
            vc = Upload(vc_bytes, 256);
            if (sh.vc_layout) sh.vc_layout->Copy(vc.cpu, s.vsc.data());
            else std::memcpy(vc.cpu, s.vsc.data(), sizeof(s.vsc));
            if (version) {
                if (sh.bounded_bank) queued_vertex_upload_.RememberBoundedBank(version, s.vs->native_program, vc.gpu);
                else queued_vertex_upload_.Remember(version, s.vs->native_program, sh.vc_layout, vc.gpu);
            }
            if (whole_version) queued_vertex_upload_.RememberWholeBank(whole_version, vc.gpu);
        }
    } else {
        ++unused_vertex_constant_draws_;
        unused_vertex_constant_bytes_ += vc_bytes;
    }
    if(native_recording_)native_recording_->VertexUploaded(vc_bytes,(vc_bytes+255)&~255u);
    bool full_scratch = k.scaled_line || ext_ || g_shader_hooks || cap_ ||
        native_recording_ || draw_history_.Enabled();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    full_scratch = full_scratch || temp_recomp::ObservingConsumerInput();
#endif
    const uint32_t dc_bytes = temp_recomp::PrepareDrawConstantScratch(
        c, sh.vs_dc_reads, sh.ps_dc_reads, true, full_scratch);
    bool reuse = !ext_ && !g_shader_hooks && !cap_ &&
        !native_recording_ && !draw_history_.Enabled();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    reuse = reuse && !temp_recomp::ObservingConsumerInput();
#endif
    Alloc dc{};
    if (!reuse) dc = Upload(dc_bytes, 256);
    const auto& fragment = Fragment(s);
    FillSurfaceConstants(s, fragment, size, c);
    if (sh.f24 && sh.f24_rhw) c.surf[3] = size.dx;
    else if (const Target* target = bound_rt_ ? bound_rt_ : bound_ds_)  // below console size it has that pixel anyway
        c.surf[3] = 0.5f * std::min({1.0f, float(size.w) / target->w, float(size.h) / target->h});
    if (sh.f24_bias) {
        const auto& pipeline = Pipeline(s);
        c.native_f24[0] = pipeline.depth_bias;
        c.native_f24[1] = float(bound_ds_->w) / size.w;
        c.native_f24[2] = float(bound_ds_->h) / bound_ds_->gh;
        c.native_f24[3] = pipeline.slope_bias;
    }
    FillFogConstants(fragment, sh.prog, c);
    // The reflected vertex and pixel shaders both leave pc unread. Keep the
    // reference colors for other stages, external shaders and CPU observers.
    const bool skip_colors = !full_scratch && !sh.vs_dc_reads.reads_selected_range &&
        !sh.ps_dc_reads.reads_selected_range && sh.vs_dc_reads.known && sh.ps_dc_reads.known;
    FillCombinerConstants(s, fragment, c, skip_colors);
    if (ext_) ext_->Constants(reinterpret_cast<float(*)[4]>(vc.cpu), c.ext, bound_rt_, k.blend ? s.controls.blend_source : 1);
    const uint32_t observable_bytes = full_scratch ? sizeof(DrawConstants) : dc_bytes;
    FillTextureConstants(s, fragment, stages, c, observable_bytes);
    if (sh.fixed_transform) {
        FillTransformConstants(s, size, c, observable_bytes, FixedVertexBlend(sh.fk) != 0);
        const auto& controls = FixedVertex(s);
        if (observable_bytes > offsetof(DrawConstants, mat) || sh.fk.types)
            FillLightConstants(s, controls, sh.fk, c);
    }
    const auto bytes = std::as_bytes(std::span(&c, 1)).first(dc_bytes);
    if (reuse) dc.gpu = draw_constant_upload_.Find(bytes);
    if (!dc.gpu || !reuse) {
        if (reuse) dc = Upload(dc_bytes, 256);
        std::memcpy(dc.cpu, bytes.data(), dc_bytes);
        g_perf.constant_bytes += dc_bytes;
        if (reuse) draw_constant_upload_.Remember(bytes, dc.gpu);
    }
    g_perf.constant_full_bytes += sizeof(DrawConstants);
    // The proven-unused bank still receives a valid aligned address. Reuse the
    // existing draw allocation; no dummy buffer or additional allocation needed.
    draw_bindings_.Constants(cl_.Get(),unused?dc.gpu:vc.gpu,dc.gpu,reuse);
}

// bytes of level 0 a capture lists for a texture: two DXT1 blocks, one DXT3 or DXT5 block, four 32 bit texels
constexpr uint32_t kCapHeadBytes = 16;

// A dumped texture as guest memory holds it at its first bind of the capture, over the span it is uploaded from: how many
// of its levels are all zero and how level 0 begins. tex_<address>.bmp is what the GPU sampled, so the two tell a texture
// the title left zero from bytes the renderer decoded wrong. zero: every level is all zero
std::string GuestTextureBytes(const TextureDesc& d, bool& zero,
                              const temp_recomp::D3D12GuestMemory& guest) {
    const uint8_t* p = guest.Map(d.data);
    uint32_t zero_levels = 0;
    for (uint32_t l = 0; l < d.levels; l++) {
        const uint8_t* level = p + LevelOffset(d, l);
        if (std::all_of(level, level + LevelSize(d, l), [](uint8_t b) { return b == 0; })) zero_levels++;
    }
    zero = zero_levels == d.levels;
    char text[160];
    snprintf(text, sizeof(text), "fmt %X %s %ux%u levels %u: %u guest bytes, %u of the levels all zero, level 0 begins",
             d.format, Format(d.format).name, d.width, d.height, d.levels, TotalSize(d), zero_levels);
    std::string s = text;
    uint32_t head = std::min(kCapHeadBytes, LevelSize(d, 0));
    for (uint32_t i = 0; i < head; i++) {
        snprintf(text, sizeof(text), " %02X", p[i]);
        s += text;
    }
    return s;
}

void D3D12Backend::CaptureTextures(const State& s, const DrawTextures& stages) {
    const auto& samplers = sampler_source_ ? source_samplers_ : s.samplers;
    auto cube = [&](int i) {
        const auto& sampler = samplers[size_t(i)];
        fprintf(cap_, " cube address %u %u %u flags %X", unsigned(sampler.address_u), unsigned(sampler.address_v),
                unsigned(sampler.address_w), sampler.flags);
    };
    for (int i = 0; i < 4; i++) {
        ID3D12Resource* res = stages.res[i];
        if(ImageBound(s.images[size_t(i)])){
            const auto&image=s.images[size_t(i)];const auto&info=image.description;
            bool target=targets_.count(SizedTargetKey(image.identity,info.shadow!=0,info.width,info.height));
            fprintf(cap_," | t%d native %08X fmt %u %ux%u%s%s",i,image.identity,unsigned(info.format),info.width,info.height,target?" target":"",res?"":" unbound");
            if(stages.info[i].kind==kTexCube)cube(i);
            if(res&&!target&&stages.info[i].kind!=kTex3D&&cap_seen_.insert(image.identity).second){bool zero=false;
                auto detail=image.reader?image.reader->Debug(image,zero):std::string("native packed image");
                cap_tex_.push_back({res,stages.sv[i].Format,image.identity,info.width,info.height,std::move(detail),zero,
                    stages.info[i].kind==kTexCube});}
            continue;
        }
        TextureDesc d;
        uint32_t header = s.textures[size_t(i)];
        if (!header) continue;
        if (!DescribeGuestTexture(header, d)) {
            fprintf(cap_, " | t%d %08X no texture (common %08X)", i, header, guest_memory_.Read32(header));
            continue;
        }
        bool tg = targets_.count(SizedTargetKey(d.data, Format(d.format).depth, d.width, d.height));
        fprintf(cap_, " | t%d %08X fmt %X %ux%u%s%s", i, d.data, d.format, d.width, d.height, tg ? " target" : "",
                res ? "" : " unbound");
        if (d.cube) cube(i);
        if (res && !tg && stages.info[i].kind != kTex3D && cap_seen_.insert(d.data).second) {
            bool zero;
            std::string guest = GuestTextureBytes(d, zero, guest_memory_);
            cap_tex_.push_back({res, stages.sv[i].Format, d.data, d.width, d.height, std::move(guest), zero, d.cube});
        }
    }
}

// s.vsc holds the 192 vertex shader constants in hardware order: D3D register + 96
constexpr int kVsConstants = 192;
constexpr int kVsConstantBias = 96;

void D3D12Backend::CaptureInputs(const State& s, const Assembled& a, const DrawConstants& c) {
    fprintf(cap_, "\n     verts");
    uint32_t n = 0;
    for (int r = 0; r < 16; r++) n += (a.regs >> r) & 1;
    for (size_t v = 0; v < std::min<size_t>(4, n ? a.vertices.size() / (n * 4) : 0); v++) {
        fprintf(cap_, " [");
        for (uint32_t k = 0; k < n * 4; k++) fprintf(cap_, " %g", a.vertices[v * n * 4 + k]);
        fprintf(cap_, " ]");
    }
    if (a.vertices.empty()) {
        // Raw/native draws do not populate vertices. Record the actual bounded
        // input bytes and layout, without decoding them or allocating a copy.
        // At most four submitted vertices and 64 bytes per buffer are captured.
        for (unsigned r = 0; r < 16; ++r) if ((a.regs >> r) & 1) {
            const auto& e = a.elements[r];
            fprintf(cap_, "\n     native input r%u buffer %u format %u offset %u decode %u",
                    r, e.buffer, e.format, e.offset, unsigned((a.decode >> (4 * r)) & 15));
        }
        const unsigned submitted = a.index_count ? a.index_count : a.draw_count;
        for (unsigned v = 0; v < std::min(4u, submitted); ++v) {
            int64_t index = v;
            if (a.index_count) {
                if (!a.index_src) { fprintf(cap_, "\n     native indices unavailable"); break; }
                uint32_t raw = 0;
                const unsigned bytes = a.index16 ? 2 : 4;
                std::memcpy(&raw, static_cast<const uint8_t*>(a.index_src) + size_t(v) * bytes, bytes);
                index = int64_t(raw) + a.base_vertex;
            }
            if (index < 0 || uint64_t(index) >= a.vertex_count) {
                fprintf(cap_, "\n     native vertex %u index %lld out of range", v, (long long)index);
                continue;
            }
            for (unsigned b = 0; b < std::min<size_t>(a.buffer_count, a.buffers.size()); ++b) {
                const auto& buffer = a.buffers[b];
                const uint64_t offset = uint64_t(index) * buffer.stride;
                fprintf(cap_, "\n     native vertex %u index %lld buffer %u stride %u bytes",
                        v, (long long)index, b, buffer.stride);
                if (!buffer.src || offset >= buffer.bytes) { fprintf(cap_, " unavailable"); continue; }
                const size_t count = size_t(std::min<uint64_t>(64,
                    std::min<uint64_t>(buffer.stride ? buffer.stride : buffer.bytes, buffer.bytes - offset)));
                for (size_t k = 0; k < count; ++k) fprintf(cap_, " %02X", buffer.src[offset + k]);
            }
        }
    }
    for (int r = 0; r < kVsConstants; r++) {
        const auto& v = s.vsc[r];
        if (v[0] || v[1] || v[2] || v[3]) {
            fprintf(cap_, "\n     c%d %g %g %g %g", r - kVsConstantBias, v[0], v[1], v[2], v[3]);
        }
    }
    fprintf(cap_, "\n     pc");
    for (size_t r = 0; r < std::size(c.pc); r++) {
        fprintf(cap_, " (%.3f %.3f %.3f %.3f)", c.pc[r][0], c.pc[r][1], c.pc[r][2], c.pc[r][3]);
    }
    // fixed function draws: world, view, projection and viewport as one matrix, one row per column of positions
    if (!UsesProgrammableVertexShader(s)) {
        fprintf(cap_, "\n     wvp");
        for (int r = 0; r < 4; r++) fprintf(cap_, " (%g %g %g %g)", c.wvp[r * 4], c.wvp[r * 4 + 1], c.wvp[r * 4 + 2], c.wvp[r * 4 + 3]);
    }
}

// the draw's line: its state, then its textures
void D3D12Backend::CaptureDraw(const State& s, uint32_t prim, uint32_t count, const PsoKey& k, const DrawConstants& c,
                               const DrawTextures& stages) {
    cap_values_.Draw(cap_i_,s,c);
    fprintf(cap_,
            "%04u draw rt %08X ds %08X prim %u count %u vs %08X ps %08X blend %u %X %X %X zen %u %X zwrite %u "
            "zbias %d %.2f cull %u%s cw %X c0 %.3f %.3f %.3f %.3f sten %u %X %X %X atest %.0f %.0f",
            cap_i_++, bound_rt_ ? bound_rt_->data : 0, bound_ds_ ? bound_ds_->data : 0, prim, count, s.vs_handle, s.ps ? s.ps->handle : 0, k.blend,
            k.blend ? s.controls.blend_source : 0, k.blend ? s.controls.blend_destination : 0,
            k.blend ? s.controls.blend_operation : 0, k.zen, k.zen ? s.controls.depth_function : 0, k.zwrite, k.zbias, k.zslope, k.cull, k.cull ? (k.ccw ? " ccw" : " cw") : "", k.wmask, c.pc[0][0], c.pc[0][1],
            c.pc[0][2], c.pc[0][3], k.sten, k.sten ? s.controls.stencil_function : 0, k.smask, k.sten ? s.controls.stencil_pass : 0, c.misc[1], c.misc[0]);
    fprintf(cap_, " surface %.0fx%.0f clip %u %u %u %u %u", c.surf[0], c.surf[1],
            s.surface_clip.enabled, s.surface_clip.x, s.surface_clip.y, s.surface_clip.w, s.surface_clip.h);
    CaptureTextures(s, stages);
}

// small draws, and every draw while XBE_CAPTURE_PROBE is on: their inputs and constants; then ends the draw's line
void D3D12Backend::EndDrawCapture(const State& s, const Assembled& a, uint32_t count, const DrawConstants& c) {
    if (count <= kQuadVertices || probe_rb_) CaptureInputs(s, a, c);
    fputc('\n', cap_);
}

// each shader's file once, as translated; every draw names the ones it used
void D3D12Backend::CaptureShader(const char* kind, uint64_t key, const std::string& src) {
    char name[48];
    snprintf(name, sizeof(name), "%s_%016llX.hlsl", kind, (unsigned long long)key);
    if (cap_sh_.insert(key).second) {
        if (FILE* f = _wfopen((cap_dir_ / name).c_str(), L"w")) {
            fwrite(src.data(), 1, src.size(), f);
            fclose(f);
        }
    }
    fprintf(cap_, "     %s\n", name);
}

void D3D12Backend::CaptureShaders(const State& s, const Assembled& a, const DrawShaders& sh, const PixelKey& pk) {
    CaptureShader("vs", sh.vkey, DrawVertexShaderSource(s, a, sh));
    CaptureShader("ps", sh.pkey, DrawPixelShaderSource(pk, sh, HasNativePixelCombiner(s) ? s.ps->native_combiner.get() : nullptr, pk.native_fixed_key?NativeFixedPixelProgram(s):nullptr, PixelArithmetic()));
}

D3D12_SRV_DIMENSION NullViewDimension(uint8_t kind) {
    if (kind == kTexCube) return D3D12_SRV_DIMENSION_TEXTURECUBE;
    if (kind == kTex3D) return D3D12_SRV_DIMENSION_TEXTURE3D;
    return D3D12_SRV_DIMENSION_TEXTURE2D;
}

// A small draw whose every float2 input lies in 0..1: sprites, HUD pieces, text, full screen passes. The console's
// pixel centres sample such a quad from its first texel to half a texel short of its far edge; upscaled, the far
// edge's last half texel is drawn too, and wrapped it blends in the opposite edge (thin dark lines on HUD sprites).
// Clamped, it takes the edge texel instead, which a wrapped texture used once over 0..1 has there anyway.
bool UnitTexcoords(const Assembled& a) {
    return temp_recomp::HasUnitTextureCoordinates(a);
}

// a stage without a texture gets a null view of its kind; the samplers read the views after
bool ReuseSrvTables() {
    static const bool reuse = [] {
        const char* value = std::getenv("TEMP_RECOMP_SRV_REUSE");
        return value && std::strcmp(value, "1") == 0;
    }();
    return reuse;
}
template<bool Timed>
void D3D12Backend::SetTextureViewsAndSamplers(const State& s, const Assembled& a, DrawTextures& stages,std::optional<bool>unit_hint) {
    using PerfScope = temp_recomp::StaticDiagnosticScope<PerfClock, Timed>;
    const bool reuse = ReuseSrvTables();
    for (int i = 0; i < 4; i++) {
        D3D12_SHADER_RESOURCE_VIEW_DESC& sv = stages.sv[i];
        if (!stages.res[i]) {
            sv.ViewDimension = NullViewDimension(stages.info[i].kind);
            sv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            stages.sources[i]=&null_srv_source_;
        }
    }
    temp_recomp::D3D12SrvTable::Result table{};
    {
        PerfScope timer{g_perf.view_srv};
        auto allocate = [this](uint32_t n) { return AllocSrvSlots(n); };
        auto handle = [this](uint32_t i) { return srv_addresses_.Cpu(i); };
        if(use_srv_sources_){
            if(!srv_sources_)throw std::logic_error("Native CPU SRV source pool is missing");
            const auto copy = [&] {
                auto slot = allocate(4);
                temp_recomp::CopySrvSourceTable(*srv_sources_, handle(slot), stages.sources, stages.res, stages.sv);
                return temp_recomp::D3D12SrvTable::Result{slot, false};
            };
            if (!cap_ && !native_recording_ && !draw_history_.Enabled()) {
                table = exact_srv_table_.GetOrCreate(stages.res, stages.sources, stages.sv, copy);
            } else {
                table = srv_table_.GetOrCreateWith(stages.res, stages.sv, reuse, copy);
            }
        }else table = srv_history_
            ? srv_history_->GetOrCreate(dev_.Get(), stages.res, stages.sv, reuse, allocate, handle)
            : srv_table_.GetOrCreate(dev_.Get(), stages.res, stages.sv, reuse, allocate, handle);
    }
    if (diag::Perf()) { g_perf.srv_hits += table.reused; g_perf.srv_misses += !table.reused; }
    bool unit_coordinates;
    {
        PerfScope timer{g_perf.view_uv};
        bool unused=!unit_hint&&!a.native_fetch&&a.vertices.empty()&&a.vertex_count&&a.vertex_count<=4096&&
            !sampler_source_&&!cap_&&!native_recording_&&
            std::none_of(s.samplers.begin(),s.samplers.end(),UnitCoordinatesAffectSampler);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        unused=unused&&!temp_recomp::ObservingConsumerInput();
#endif
        if(unused){unit_coordinates=false;++skipped_unit_coordinate_scans_;}
        else unit_coordinates=unit_hint?*unit_hint:UnitTexcoords(a);
    }
    uint32_t samplers;
    { PerfScope timer{g_perf.view_samplers}; samplers = EnsureStageSamplers(s, stages, unit_coordinates); }
    {
        PerfScope timer{g_perf.view_tables};
        draw_bindings_.Table(cl_.Get(), 2, srv_addresses_.Gpu(table.slot));
        draw_bindings_.Table(cl_.Get(), 3, sampler_pages_.Gpu(samplers));
    }
}

// Opt-in bounded framing diagnostics: start seconds,duration seconds[,frame stride]. Values
// are observed at native consumption, never used to change game state.
void D3D12Backend::TraceNativeView(uint64_t frame,const State&s,const Assembled&a,uint64_t shader_key,uint32_t width,uint32_t height){
    struct Trace {bool enabled=false;double start=0,duration=0;unsigned stride=15;uint64_t frame=UINT64_MAX;unsigned in_frame=0,lines=0;uint32_t target=0;
        std::chrono::steady_clock::time_point begin=std::chrono::steady_clock::now();
        Trace(){const char*v=std::getenv("TEMP_RECOMP_TRACE_VIEW");char tail=0;
            const bool extended=v&&std::sscanf(v,"%lf,%lf,%u%c",&start,&duration,&stride,&tail)==3;
            const bool original=v&&std::sscanf(v,"%lf,%lf%c",&start,&duration,&tail)==2;
            enabled=(extended||original)&&stride>=1&&stride<=60&&std::isfinite(start)&&std::isfinite(duration)&&start>=0&&start<=3600&&duration>0&&duration<=60;}};
    static Trace t;if(!t.enabled||t.lines>=512)return;
    const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-t.begin).count();
    if(seconds<t.start||seconds>t.start+t.duration||frame%t.stride)return;
    if(t.frame!=frame){t.frame=frame;t.in_frame=0;t.target=0;}
    const auto target=ReadSurfaceIdentity(s.rt);
    if(t.in_frame>=24 || (t.in_frame>=4 && target==t.target))return;
    t.target=target;++t.in_frame;++t.lines;
    const auto&v=s.viewport;const auto&c=s.surface_clip;
    LOGR("view trace: frame %llu draw %u target %08X logical %ux%u physical %ux%u viewport %u %u %u %u clip %u %u %u %u %u windows %u/%u vs %08X",(unsigned long long)frame,t.in_frame,s.rt.native.identity,s.rt.native.width,s.rt.native.height,width,height,v.x,v.y,v.w,v.h,c.enabled,c.x,c.y,c.w,c.h,s.scissor_count,s.scissor_exclusive,s.vs_handle);
    for(unsigned slot:{0u,1u,2u,3u,10u,11u,12u,13u,14u,15u,16u,17u,18u,58u,59u,190u,191u}){const auto&value=s.vsc[slot];LOGR("view constant: frame %llu draw %u slot %u %.9g %.9g %.9g %.9g",(unsigned long long)frame,t.in_frame,slot,value[0],value[1],value[2],value[3]);}
    LOGR("view program: frame %llu draw %u vs_key %016llX",(unsigned long long)frame,t.in_frame,(unsigned long long)shader_key);
    for(unsigned stage=0;stage<4;++stage)if(ImageBound(s.images[stage])){const auto&i=s.images[stage];
        LOGR("view image: frame %llu draw %u stage %u identity %08X size %ux%u flags %u",
            (unsigned long long)frame,t.in_frame,stage,i.identity,i.description.width,i.description.height,i.description.flags);}
    // Framing probes need the screen-copy inputs in the same frame as the
    // scene transform, not a frame capture taken after that transient has passed.
    const auto submitted=a.index_count?a.index_count:a.draw_count;
    if(submitted>6)return;
    for(unsigned v=0;v<std::min(3u,submitted);++v){
        int64_t index=v;
        if(a.index_count){if(!a.index_src)break;uint32_t raw=0;unsigned bytes=a.index16?2:4;
            std::memcpy(&raw,static_cast<const uint8_t*>(a.index_src)+size_t(v)*bytes,bytes);index=int64_t(raw)+a.base_vertex;}
        if(index<0||uint64_t(index)>=a.vertex_count)continue;
        for(unsigned r:{0u,6u,7u}){
            if(!((a.regs>>r)&1))continue;const auto&e=a.elements[r];
            if(e.buffer>=a.buffer_count||e.buffer>=a.buffers.size())continue;
            if(a.native_fetch){const auto&buffer=a.buffers[e.buffer];const auto format=VertexFormat(e.format);const auto bytes=StorageOf(format).bytes;const uint64_t offset=uint64_t(index)*buffer.stride+e.offset;if(!buffer.src||offset>buffer.bytes||bytes>buffer.bytes-offset)continue;const auto value=DecodeVertexAttribute(format,{buffer.src+offset,bytes});LOGR("view packed input: frame %llu draw %u vertex %u index %lld r%u format %u %.9g %.9g %.9g %.9g",(unsigned long long)frame,t.in_frame,v,(long long)index,r,unsigned(format),value[0],value[1],value[2],value[3]);continue;}
            unsigned components=0;
            switch(e.format){case DXGI_FORMAT_R32_FLOAT:components=1;break;case DXGI_FORMAT_R32G32_FLOAT:components=2;break;
                case DXGI_FORMAT_R32G32B32_FLOAT:components=3;break;case DXGI_FORMAT_R32G32B32A32_FLOAT:components=4;break;default:continue;}
            const auto&buffer=a.buffers[e.buffer];const uint64_t offset=uint64_t(index)*buffer.stride+e.offset;
            if(!buffer.src||offset>buffer.bytes||components*4>buffer.bytes-offset)continue;
            float value[4]={0,0,0,1};std::memcpy(value,buffer.src+offset,components*4);
            LOGR("view input: frame %llu draw %u vertex %u index %lld r%u components %u decode %u %.9g %.9g %.9g %.9g",
                (unsigned long long)frame,t.in_frame,v,(long long)index,r,components,unsigned((a.decode>>(4*r))&15),value[0],value[1],value[2],value[3]);
        }
    }
}

// The host viewport covers the target. The guest viewport and scissor clip it. size is in the pixels they count,
// which a multisampled target stores several times.
void D3D12Backend::SetViewportScissor(const State& s, GuestExtent size, temp_recomp::ScissorCoverage& out) {
    if (s.scissor_count > 8) throw std::invalid_argument("Native scissor count exceeds eight regions");
    const auto* target = bound_rt_ ? bound_rt_ : bound_ds_;
    const D3D12_VIEWPORT viewport{0, 0, float(target->w), float(target->h), 0, 1};
    draw_bindings_.Viewports(cl_.Get(), 1, &viewport);

    // A raw surface clip changes raster coverage only. Vertex transforms
    // still use the Xbox viewport, and storage still uses target dimensions.
    const auto& clip = s.surface_clip;
    const auto& view = s.viewport;
    auto bounds = clip.enabled ? temp_recomp::RasterBounds{clip.x, clip.y, clip.w, clip.h}
                               : temp_recomp::RasterBounds{view.x, view.y, view.w, view.h};
    if (const auto [sx, sy] = clip.samples; sx != 1 || sy != 1) [[unlikely]] {
        bounds = {bounds.x * sx, bounds.y * sy, bounds.width * sx, bounds.height * sy};
        auto scissors = s.scissors;  // signed pixel bounds; the product keeps its sign in 32 bits
        for (size_t i = 0; i < size_t(s.scissor_count) * 4; ++i) scissors[i] *= i & 1 ? sy : sx;
        temp_recomp::PlanRasterCoverage(bounds, {size.w * sx, size.dx, target->w, target->h},
            std::span(scissors.data(), size_t(s.scissor_count) * 4), s.scissor_exclusive != 0, out);
        return;
    }
    temp_recomp::PlanRasterCoverage(bounds, {size.w, size.dx, target->w, target->h},
        std::span(s.scissors.data(), size_t(s.scissor_count) * 4), s.scissor_exclusive != 0, out);
}

void D3D12Backend::SetBlendFactorStencilRef(const State& s) {
    const auto p = pipeline_source_ ? pipeline_source_->Dynamic(s) : s.pipeline_dynamic;
    temp_recomp::RecordD3D12DrawDynamic(draw_bindings_, cl_.Get(), p, {true, true});
}

D3D_PRIMITIVE_TOPOLOGY PrimitiveTopology(const Assembled& a) {
    if (a.topology == Topology::Points) return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
    if (a.topology == Topology::Lines) {
        return a.strip ? D3D_PRIMITIVE_TOPOLOGY_LINESTRIP : D3D_PRIMITIVE_TOPOLOGY_LINELIST;
    }
    return a.strip ? D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

std::shared_ptr<const temp_recomp::GeometryRecord>D3D12GeometryResource::Readback(size_t limit)const{
    if(!Valid())throw std::logic_error("Native geometry readback outlived its device");
    if(GetCurrentThreadId()!=(thread?thread:owner->geometry_renderer_thread_.load(std::memory_order_acquire)))throw std::logic_error("Native geometry readback requires its renderer thread");
    return owner->ReadGeometryResource(*this,limit);
}
std::shared_ptr<temp_recomp::GeometryUpload>D3D12Backend::BeginGeometryUpload(const Assembled&shape){
    // Driver allocation is not a source vertex operation. Software drivers can
    // change MXCSR status/control;never leak that into the game producer.
    struct RestoreProducerFp{uint32_t csr=_mm_getcsr();~RestoreProducerFp(){_mm_setcsr(csr);}}restore_fp;
    _mm_setcsr((restore_fp.csr|0x1f80u)&~0x6000u);
    TEMP_XBE_ZONE("Native producer geometry upload");
    if(!SupportsRecordedGeometry()||!dev_||!shape.buffer_count||shape.buffer_count>16||!shape.vertices.empty()||!shape.indices.empty())
        throw std::invalid_argument("Native producer geometry requires an owned backend");
    // Price the complete canonical layout before validation reads any indices.
    uint64_t extent=0;
    for(unsigned n=0;n<shape.buffer_count;++n)extent=((extent+15)&~uint64_t(15))+shape.buffers[n].bytes;
    extent=(extent+3)&~uint64_t(3);extent+=uint64_t(shape.index_count)*(shape.index16?2u:4u);extent=(extent+15)&~uint64_t(15);
    if(!extent||extent>(8u<<20))throw std::length_error("Native producer geometry budget");
    temp_recomp::GeometryStorageLayout layout(shape);
    const auto bytes=layout.Bytes();
    if(!bytes||bytes>(8u<<20))throw std::length_error("Native producer geometry budget");
    std::lock_guard lock(producer_geometry_mutex_);
    auto [arena, slice] = producer_geometry_pool_.Reserve(*dev_.Get(), bytes);
    auto upload=std::make_shared<D3D12GeometryUpload>(this,geometry_resource_lifetime_,std::move(layout),arena,std::move(slice));
    auto*resource=&upload->resource_;
    // Clear padding once for byte-address loads crossing the final partial word.
    // Never read upload memory on the CPU.
    auto*destination=arena->mapped+resource->slice->Offset();size_t cursor=0;
    for(unsigned n=0;n<shape.buffer_count;++n){const auto at=resource->storage.BufferOffset(n);
        std::memset(destination+cursor,0,at-cursor);cursor=at+shape.buffers[n].bytes;}
    const auto index=resource->storage.IndexOffset();std::memset(destination+cursor,0,index-cursor);
    cursor=index+size_t(shape.index_count)*(shape.index16?2u:4u);std::memset(destination+cursor,0,bytes-cursor);
    if(shape.index_count)std::memcpy(destination+resource->storage.IndexOffset(),shape.index_src,size_t(shape.index_count)*(shape.index16?2u:4u));
    return upload;
}
void D3D12Backend::RetainGeometryResource(const std::shared_ptr<const D3D12GeometryResource>&geometry){
    if(!geometry||geometry->owner!=this||!geometry->Valid()||!geometry->arena||!geometry->slice)throw std::logic_error("Native geometry belongs to another or expired device");
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
    // Each draw consumes its own view metadata and source image owners. The
    // GPU needs only the original range and ordered work after recording.
    const auto& retained=geometry->ordered_retention ? geometry->ordered_retention : geometry;
#else
    const auto& retained=geometry;
#endif
    if(geometry_resource_clock_==UINT64_MAX)throw std::overflow_error("Native geometry usage identity exhausted");retained->last_use=++geometry_resource_clock_;
    if(retained->held_retention_epoch!=image_resource_retention_epoch_){CurrentFrame().geometry_resources.push_back(retained);retained->held_retention_epoch=image_resource_retention_epoch_;}
}
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
std::shared_ptr<temp_recomp::OrderedGeometryReservation>D3D12Backend::ReserveOrderedGeometry(
    const temp_recomp::GeometryStorageLayout& layout,const temp_recomp::OrderedGeometryDispatch& dispatch) {
    const auto bytes=layout.Bytes();
    if(!ordered_geometry_hardware_||!SupportsRecordedGeometry()||!bytes||bytes>GeometryArenaBytes)return {};
    if (dispatch.copy) {
        if (dispatch.kernel || dispatch.groups || dispatch.input_bytes != bytes || layout.IsIndexView())
            return {};
    } else if (!dispatch.kernel || !dispatch.kernel->ReadyFor(dev_.Get()) ||
               !temp_recomp::D3D12OrderedGeometry::ValidInput(dispatch.input_bytes,dispatch.groups)) {
        return {};
    }
    try {
        for(const auto& published:ordered_geometry_arenas_) {
            auto arena=published.load(std::memory_order_acquire).lock();
            if(!arena)continue;
            auto slice=arena->ranges->Reserve(bytes);
            if(slice)return std::make_shared<D3D12OrderedGeometryReservation>(this,geometry_resource_lifetime_,
                layout,std::move(arena),std::move(slice),dispatch);
        }
    } catch(const std::bad_alloc&) {
        return {};
    }
    return {};
}

void D3D12Backend::PrepareOrderedGeometry(const std::shared_ptr<const D3D12GeometryResource>& geometry) {
    const auto& work=geometry->ordered_work;
    if(!ordered_geometry_hardware_||geometry->owner!=this||!geometry->Valid()||!geometry->arena||!geometry->slice||
       GetCurrentThreadId()!=geometry_renderer_thread_.load(std::memory_order_acquire)||
       (geometry->thread&&geometry->thread!=GetCurrentThreadId())||
       !work->MatchesTarget(geometry->arena->res.Get(),geometry->slice->Offset(),geometry->storage.Bytes()))
        throw std::logic_error("Invalid ordered geometry target or renderer thread");
    if(work->Recorded())return;
    // The transfer itself uses the range even if no draw is subsequently issued.
    RetainGeometryResource(geometry);
    if(!work->RecordOnce(List(),geometry->arena->state,[this](size_t bytes,size_t alignment){return Upload(bytes,alignment);}))
        throw std::logic_error("Pending ordered geometry did not record");
    if(work->UsesCompute())draw_bindings_.Reset(!ext_);
}
#endif
std::shared_ptr<const D3D12GeometryResource>D3D12Backend::CreateGeometryResource(const temp_recomp::GeometryRecord&record){
    TEMP_XBE_ZONE("Native geometry resource preparation");PerfScope preparation{g_perf.geom_resident};
    if(auto opaque=record.Publication()->Resource())if(auto current=std::dynamic_pointer_cast<const D3D12GeometryResource>(opaque);current&&current->owner==this&&current->Valid()){RetainGeometryResource(current);return current;}
    const auto&mesh=record.View();auto layout=[&]{PerfScope describe{g_perf.geom_describe};return temp_recomp::GeometryStorageLayout(mesh);}();const auto bytes=layout.Bytes();
    if(!bytes||bytes>GeometryArenaBytes)return{};
    std::shared_ptr<D3D12GeometryArena>arena;std::shared_ptr<const temp_recomp::GeometryRanges::Lease>slice;
    auto reserve=[&]{TEMP_XBE_ZONE("Native geometry range reservation");PerfScope cost{g_perf.geom_reserve};for(const auto&a:geometry_arenas_)if(auto allocation=a->ranges->Reserve(bytes)){arena=a;slice=std::move(allocation);return true;}return false;};
    if(!reserve()&&geometry_arenas_.size()<GeometryArenaCount){
        auto next = std::make_shared<D3D12GeometryArena>(GeometryArenaBytes, GeometryCacheCount/GeometryArenaCount);
        auto flags = D3D12_RESOURCE_FLAG_NONE;
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
        if (ordered_geometry_hardware_) flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
#endif
        if (SUCCEEDED(next->Initialize(*dev_.Get(), D3D12_HEAP_TYPE_DEFAULT, flags))) {
            geometry_arenas_.push_back(next);reserve();
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
            if(ordered_geometry_hardware_)
                ordered_geometry_arenas_[geometry_arenas_.size()-1].store(next,std::memory_order_release);
#endif
        }
    }
    // Eviction cannot free a range still owned by source inputs or queued GPU
    // work. Bound admission cost instead of scanning/erasing the entire pool
    // repeatedly while those versions remain pinned. Ordinary upload remains
    // available when no immutable range can safely be admitted.
    for(unsigned evictions=0;(!slice||geometry_cache_.size()>=GeometryCacheCount)&&!geometry_cache_.empty()&&evictions<8;++evictions){
        TEMP_XBE_ZONE("Native geometry pool eviction");PerfScope eviction{g_perf.geom_evict};
        size_t oldest=SIZE_MAX;const auto probes=std::min<size_t>(64,geometry_cache_.size());
        for(size_t n=0;n<probes;++n){const auto at=geometry_cache_cursor_++%geometry_cache_.size();const auto&candidate=geometry_cache_[at];
            if(candidate.use_count()==1&&(oldest==SIZE_MAX||candidate->last_use<geometry_cache_[oldest]->last_use))oldest=at;
        }
        if(oldest==SIZE_MAX)break;
        if(oldest+1!=geometry_cache_.size())geometry_cache_[oldest]=std::move(geometry_cache_.back());geometry_cache_.pop_back();
        if(!slice)reserve();
    }
    if(!slice||geometry_cache_.size()>=GeometryCacheCount)return{};
    auto upload=Upload(bytes,16);if(!upload.cpu)return{};{TEMP_XBE_ZONE("Native geometry cold packing");PerfScope pack{g_perf.geom_pack};layout.Pack(mesh,{static_cast<uint8_t*>(upload.cpu),bytes});}
    if(!geometry_resource_lifetime_)geometry_resource_lifetime_=std::make_shared<const int>(0);
    auto geometry=[&]{TEMP_XBE_ZONE("Native geometry immutable metadata");PerfScope metadata{g_perf.geom_metadata};return std::make_shared<D3D12GeometryResource>(this,geometry_resource_lifetime_,GetCurrentThreadId(),std::move(layout),arena,std::move(slice),UnitTexcoords(mesh));}();
    // The copy itself is GPU use,even when a later draw is rejected. Retain the
    // range lease before recording it;whole-resource references alone are not
    // sufficient to prevent early reuse of this suballocation.
    RetainGeometryResource(geometry);{TEMP_XBE_ZONE("Native geometry cold GPU copy");PerfScope commands{g_perf.geom_commands};Transition(arena->res.Get(),arena->state,D3D12_RESOURCE_STATE_COPY_DEST);
    List()->CopyBufferRegion(arena->res.Get(),geometry->slice->Offset(),upload.res,upload.off,bytes);
    Transition(arena->res.Get(),arena->state,D3D12_RESOURCE_STATE_GENERIC_READ);}
    geometry_cache_.push_back(geometry);++geometry_resource_uploads_;geometry_resource_upload_bytes_+=bytes;record.Publication()->Publish(geometry);return geometry;
}
std::shared_ptr<const temp_recomp::GeometryRecord>D3D12Backend::ReadGeometryResource(const D3D12GeometryResource&geometry,size_t limit){
    if(geometry.owner!=this||!geometry.Valid()||!geometry.arena||!geometry.slice)throw std::logic_error("Invalid native geometry readback owner");
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
    if(geometry.ordered_work&&!geometry.ordered_work->Recorded())throw std::logic_error("Ordered geometry readback requires recorded work");
#endif
    const auto bytes=geometry.storage.Bytes();if(bytes>limit)throw std::length_error("Native geometry readback budget");
    ComPtr<ID3D12Resource>readback;D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};auto desc=BufferDesc(bytes);
    if(FAILED(dev_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback))))throw std::runtime_error("Native geometry readback allocation failed");
    // GENERIC_READ includes COPY_SOURCE. Keep the destination and the exact
    // source range alive if submission or the wait throws after recording.
    auto& commands = *List();
    CurrentFrame().RetainGeometryReadback(readback, geometry.arena, geometry.slice);
    ++geometry_resource_readbacks_;
    commands.CopyBufferRegion(readback.Get(), 0, geometry.arena->res.Get(), geometry.slice->Offset(), bytes);
    Submit(true, GpuWaitReason::Readback);
    void*data=nullptr;D3D12_RANGE range{0,bytes};if(FAILED(readback->Map(0,&range,&data)))throw std::runtime_error("Native geometry readback mapping failed");
    std::shared_ptr<const temp_recomp::GeometryRecord>out;
    try{auto decoded=geometry.storage.Unpack({static_cast<const uint8_t*>(data),bytes});out=temp_recomp::CaptureGeometry(decoded->mesh,limit);}catch(...){readback->Unmap(0,nullptr);throw;}
    D3D12_RANGE written{0,0};readback->Unmap(0,&written);return out;
}

// false when a buffer got no upload memory (logged by Upload): the draw is skipped
bool D3D12Backend::BindNativeVertexFetch(const Assembled&a,const D3D12GeometryResource*resident){
    if(!a.native_fetch||ext_)throw std::logic_error("Packed vertex fetch requires the owned native backend");
    std::array<uint32_t,16>offsets{};uint64_t bytes=0;
    if(!resident)for(unsigned n=0;n<a.buffer_count;++n){offsets[n]=uint32_t(bytes);bytes=(bytes+a.buffers[n].bytes+3)&~uint64_t(3);}
    const uint64_t meta=(bytes+255)&~uint64_t(255);if(meta>temp_recomp::GeometryRecord::DefaultLimit)throw std::length_error("Packed vertex GPU upload budget");
    Alloc allocation=Upload((resident?0:meta)+256,256);if(!allocation.cpu)return false;
    uint64_t address=allocation.gpu;uint32_t(*description)[4]=reinterpret_cast<uint32_t(*)[4]>(static_cast<uint8_t*>(allocation.cpu)+(resident?0:meta));std::memset(description,0,256);
    if(resident)address=resident->arena->gpu+resident->slice->Offset();
    else for(unsigned n=0;n<a.buffer_count;++n){const auto&v=a.buffers[n];auto*to=static_cast<uint8_t*>(allocation.cpu)+offsets[n];std::memcpy(to,v.src,v.bytes);std::memset(to+v.bytes,0,(-v.bytes)&3u);}
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(!resident)for(unsigned n=0;n<a.buffer_count;++n){const auto&v=a.buffers[n];temp_recomp::ConsumedInput(5,{n,v.stride,0},{static_cast<const uint8_t*>(allocation.cpu)+offsets[n],v.bytes});}
#endif
    // SV_VertexID addressing is explicit: issue indexed draws with base0 and
    // apply the validated signed base to the raw index inside the vertex entry.
    for(unsigned r=0;r<16;++r)if(a.regs>>r&1){const auto&e=a.elements[r];description[r][0]=uint32_t(resident?resident->storage.BufferOffset(e.buffer):offsets[e.buffer])+e.offset;description[r][1]=a.buffers[e.buffer].stride;description[r][2]=uint32_t(a.base_vertex);}
    OrderedList()->SetGraphicsRootShaderResourceView(4,address);OrderedList()->SetGraphicsRootConstantBufferView(5,allocation.gpu+(resident?0:meta));return true;
}
// The caller supplies a single indexed stream. Reserve both primary
// ranges together, keeping the same offsets as separate uploads.
D3D12Backend::Alloc D3D12Backend::UploadIndexedVertexBuffer(const Assembled& a) {
    auto& frame = CurrentFrame();
    const auto& vertex = a.buffers[0];
    if (!frame.upload || !frame.map || !vertex.src || !vertex.bytes || !a.index_src) return {};
    const auto capacity = PrimaryUploadCapacity(frame);
    const uint64_t index_offset = (uint64_t(vertex.bytes) + 3) & ~uint64_t(3);
    const uint64_t index_bytes = uint64_t(a.index_count) * (a.index16 ? 2 : 4);
    Alloc upload;
    if (frame.upload_gpu > UINT64_MAX - capacity ||
        temp_recomp::TryD3D12PrimaryUpload(dev_.Get(), frame.upload.Get(), frame.map,
            capacity, frame.used, index_offset + index_bytes, 16, upload, &frame.upload_gpu) != S_OK) return {};

    upload_reuse_fence_ = 0;
    g_perf.upload += vertex.bytes + index_bytes;
    g_perf.upload_peak = std::max(g_perf.upload_peak, frame.used + frame.upload_pages.Used());
    std::memcpy(upload.cpu, vertex.src, vertex.bytes);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::ConsumedInput(5, {0, vertex.stride, 0}, {upload.cpu, vertex.bytes});
#endif
    const D3D12_VERTEX_BUFFER_VIEW view{upload.gpu, vertex.bytes, vertex.stride};
    cl_->IASetVertexBuffers(0, 1, &view);
    return {upload.res, upload.off + index_offset, upload.cpu + index_offset, upload.gpu + index_offset};
}

bool D3D12Backend::UploadVertexBuffers(const Assembled& a, bool use_pipeline_layout) {
    D3D12_VERTEX_BUFFER_VIEW vbv[16];
    bool compact = a.buffer_count > 1 && !a.native_fetch &&
        !ext_ && !g_shader_hooks && !cap_ && !native_recording_ && !draw_history_.Enabled();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    compact = compact && !temp_recomp::ObservingConsumerInput();
#endif
    static constexpr std::array<uint16_t, 16> no_prefixes{};
    std::array<uint16_t, 16> uncached;
    const auto& extents = compact
        ? (use_pipeline_layout ? last_stream_prefixes_.Get(a) : (uncached = temp_recomp::VertexStreamPrefixes(a)))
        : no_prefixes;
    bool grouped = a.buffer_count >= 3 && a.buffer_count <= a.buffers.size() &&
        !ext_ && !g_shader_hooks && !cap_ && !native_recording_ && !draw_history_.Enabled();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    grouped = grouped && !temp_recomp::ObservingConsumerInput();
#endif
    if (grouped) {
        auto& frame = CurrentFrame();
        temp_recomp::D3D12VertexUploadPlan plan;
        const auto streams = std::span(a.buffers).first(a.buffer_count);
        const auto size = [&](size_t slot, const VertexBuffer& buffer) noexcept {
            const uint32_t width = extents[slot];
            const bool pack = compact && temp_recomp::CanCompactVertexStream(buffer, a.vertex_count, width);
            return std::pair{pack ? width : buffer.stride, pack ? width * a.vertex_count : buffer.bytes};
        };
        const bool shared = SharedUpload(frame);
        Alloc group;
        if ((shared || (frame.upload && frame.map)) && temp_recomp::PlanD3D12PrimaryVertexStreams(
                streams, frame.used, PrimaryUploadCapacity(frame), shared ? 0 : frame.upload_gpu, vbv, plan, size) &&
            (!shared || TryFramePrimary(frame, PrimaryUploadCapacity(frame),
                plan.end - vbv[0].BufferLocation, 16, group) == S_OK)) {
            const auto group_base = shared ? vbv[0].BufferLocation : frame.upload_gpu;
            for (unsigned slot = 0; slot < a.buffer_count; ++slot) {
                const auto& buffer = a.buffers[slot];
                auto& view = vbv[slot];
                const auto relative = view.BufferLocation - group_base;
                auto* output = (shared ? group.cpu : frame.map) + relative;
                if (shared) view.BufferLocation = group.gpu + relative;
                if (view.StrideInBytes != buffer.stride)
                    temp_recomp::CopyVertexStreamPrefix(output, buffer, a.vertex_count, view.StrideInBytes);
                else
                    std::memcpy(output, buffer.src, buffer.bytes);
            }
            frame.used = plan.end;
            g_perf.upload += plan.bytes;
            g_perf.upload_peak = std::max(g_perf.upload_peak, frame.used + frame.upload_pages.Used());
            cl_->IASetVertexBuffers(0, a.buffer_count, vbv);
            return true;
        }
    }
    for (uint32_t i = 0; i < a.buffer_count; i++) {
        const VertexBuffer& b = a.buffers[i];
        const unsigned width = extents[i];
        const bool pack = compact && temp_recomp::CanCompactVertexStream(b, a.vertex_count, width);
        const uint32_t upload_bytes = pack ? width * a.vertex_count : b.bytes;
        Alloc vb = Upload(upload_bytes, 16);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(!vb.cpu)temp_recomp::ObservedDrawSkip(temp_recomp::InputDrawReason::VertexUpload);
#endif
        if (!vb.cpu) return false;
        if (pack) temp_recomp::CopyVertexStreamPrefix(vb.cpu, b, a.vertex_count, width);
        else std::memcpy(vb.cpu, b.src, b.bytes);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        temp_recomp::ConsumedInput(5,{i,b.stride,0},{static_cast<const uint8_t*>(vb.cpu),b.bytes});
#endif
        vbv[i] = {vb.gpu, upload_bytes, pack ? width : b.stride};
    }
    cl_->IASetVertexBuffers(0, a.buffer_count, vbv);
    return true;
}

bool D3D12Backend::QueueStrip(const OwnedGeometry& owner, const temp_recomp::ScissorCoverage& coverage,
                              const PsoKey& key, ID3D12PipelineState* pipeline, const DrawShaders& shaders) {
    if (coverage.count != 1) return false;
    auto& state = *strip_batches_;
    const auto& mesh = owner->View();
    if (state.extent_pipeline != pipeline) {
        state.extent_pipeline = pipeline;
        state.extents = temp_recomp::VertexStreamPrefixes(mesh);
    }
    StripBatch::Layout layout;
    if (!StripBatch::Describe(mesh, state.extents, mesh.buffer_count > 1, layout))
        return false;

    // Both setters drain old strips before making a real change. The same
    // registered PSO owns the input formats and element offsets of the run.
    draw_bindings_.Topology(cl_.Get(), D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    const auto& rect = coverage.regions[0];
    const D3D12_RECT scissor{rect.left, rect.top, rect.right, rect.bottom};
    draw_bindings_.Scissors(cl_.Get(), 1, &scissor);
    if (state.original != pipeline) FlushStripBatch();
    if (!state.pending.Append(owner, layout)) {
        if (state.pending.Empty()) return false;
        FlushStripBatch();
        if (!state.pending.Append(owner, layout)) return false;
    }
    if (state.pending.Size() == 1) {
        state.original = pipeline;
        state.key = key;
        state.vs = shaders.vs_code;
        state.ps = shaders.ps_code;
    }
    return true;
}

ID3D12PipelineState* D3D12Backend::StripRestartPipeline(StripBatchState& state) {
    for (unsigned n = 0; n < state.variant_count; ++n)
        if (state.variants[n].original == state.original) return state.variants[n].restart.Get();
    if (state.variant_count == state.variants.size()) return nullptr;

    // Lazily prepare only pipelines that actually reach the merge threshold.
    // Keep successful and refused entries bounded and alive through GPU use.
    auto& variant = state.variants[state.variant_count++];
    variant.original = state.original;
    const auto stable = [this](ID3DBlob* code, uint64_t hash) {
#if TEMP_RECOMP_BUILD_DXC_SHADERS
        if (!dxc_path_.empty()) {
            const auto* found = shader_bytecode_.FindCompiled(hash);
            return found && found->second.stable_strip_inputs;
        }
#endif
        return code && temp_recomp::ShaderHasStableStripInputs(code->GetBufferPointer(), code->GetBufferSize());
    };
    if (!stable(state.vs.Get(), state.key.vs) || !stable(state.ps.Get(), state.key.ps)) return nullptr;

    auto created = temp_recomp::CreateD3D12DrawPipeline(*dev_.Get(), state.key, root_.Get(),
        DrawShaderBytecode(*state.vs.Get()), DrawShaderBytecode(*state.ps.Get()), {},
        D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF);
    if (SUCCEEDED(created.status)) variant.restart = std::move(created.pipeline);
    return variant.restart.Get();
}

void D3D12Backend::FlushStripBatch() {
    if (!strip_batches_ || strip_batches_->pending.Empty() || strip_batches_->draining) return;
    auto& state = *strip_batches_;
    state.draining = true;
    struct Finish {
        StripBatchState& state;
        ~Finish() {
            state.pending.Clear();
            state.vs.Reset();
            state.ps.Reset();
            state.draining = false;
        }
    } finish{state};

    if (state.pending.Size() >= StripBatch::Minimum) {
        auto& frame = CurrentFrame();
        const auto upload = state.pending.Upload();
        const auto start = (frame.used + 15) & ~uint64_t(15);
        ID3D12PipelineState* pipeline = nullptr;
        const auto available = PrimaryUploadCapacity(frame);
        if (start <= available && upload.size <= available - start &&
            std::all_of(state.pending.Entries().begin(), state.pending.Entries().end(), [](const auto& owner) {
                const auto& mesh = owner->View();
                return StripBatch::SequentialQuad(mesh) ||
                    temp_recomp::NativeVertexIndicesWithinBounds(mesh.index_src, mesh.index_count, true,
                        mesh.base_vertex, mesh.vertex_count);
            }))
            pipeline = StripRestartPipeline(state);
        Alloc data;
        if (pipeline && TryFramePrimary(frame, available, upload.size, 16, data) == S_OK) {
            state.pending.Write(data.cpu, upload);
            std::array<D3D12_VERTEX_BUFFER_VIEW, 16> views;
            const auto& streams = state.pending.Streams();
            for (unsigned n = 0; n < streams.streams; ++n)
                views[n] = {data.gpu + upload.vertex_offsets[n],
                            state.pending.Rows() * streams.strides[n], streams.strides[n]};
            const D3D12_INDEX_BUFFER_VIEW indices{data.gpu + upload.index_offset,
                state.pending.Indices() * 2, DXGI_FORMAT_R16_UINT};

            // The binding cache still describes the original PSO. The merged
            // draw uses the same root bindings, topology and per-strip order.
            cl_->SetPipelineState(pipeline);
            cl_->IASetVertexBuffers(0, streams.streams, views.data());
            cl_->IASetIndexBuffer(&indices);
            cl_->DrawIndexedInstanced(state.pending.Indices(), 1, 0, 0, 0);
            cl_->SetPipelineState(state.original);
            g_perf.upload += upload.size;
            g_perf.upload_peak = std::max(g_perf.upload_peak, frame.used + frame.upload_pages.Used());
            state.source_draws += state.pending.Size();
            ++state.draws;
            return;
        }
    }
    // The original scissor, constants and PSO are still bound.
    for (const auto& owner : state.pending.Entries()) DrawGeometry(owner->View());
}

void D3D12Backend::DrawGeometry(const Assembled& a, const temp_recomp::ScissorCoverage* clip,
                                const D3D12GeometryResource* resident, bool use_pipeline_layout,
                                const temp_recomp::QueuedPageGeometry* borrowed) {
    FlushStripBatch();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(clip&&!clip->count)temp_recomp::ObservedDrawSkip(temp_recomp::InputDrawReason::EmptyScissor);
#endif
    if(clip&&!clip->count)return;
    auto draw=[&](auto issue) {
        // The strip queue was drained on entry. Geometry setup may submit
        // for upload space, so mark the active list dirty at the actual draw.
        auto* commands = cl_.Get();
        device_work_dirty_ = true;
        if (!clip) {
            issue(*commands);
            return;
        }
        for (unsigned n = 0; n < clip->count; ++n) {
            const auto& region = clip->regions[n];
            const D3D12_RECT rect{region.left, region.top, region.right, region.bottom};
            draw_bindings_.Scissors(commands, 1, &rect);
            issue(*commands);
        }
    };
    Alloc ib;
    const uint64_t direct = borrowed ? KeepProducerRange(*borrowed) : 0;
    if (borrowed) {
        [[maybe_unused]] static const bool reported = [] {
            LOGR("native queued producer upload: first draw bound");
            return true;
        }();
        const D3D12_VERTEX_BUFFER_VIEW view{direct + borrowed->Storage().BufferOffset(0),
            a.buffers[0].bytes,a.buffers[0].stride};
        cl_->IASetVertexBuffers(0,1,&view);
    } else if(a.native_fetch){if(!BindNativeVertexFetch(a,resident))return;}
    else if(resident){
        ++geometry_resource_binds_;if(diag::Perf()){++g_perf.typed_gpu_draws;g_perf.typed_gpu_storage_bytes+=resident->storage.Bytes();}
        D3D12_VERTEX_BUFFER_VIEW views[16];const auto base=resident->arena->gpu+resident->slice->Offset();
        for(unsigned n=0;n<a.buffer_count;++n)views[n]={base+resident->storage.BufferOffset(n),a.buffers[n].bytes,a.buffers[n].stride};
        cl_->IASetVertexBuffers(0,a.buffer_count,views);
    } else {
        if (a.buffer_count == 1 && a.index_count) ib = UploadIndexedVertexBuffer(a);
        if (!ib.cpu && !UploadVertexBuffers(a, use_pipeline_layout)) return;
    }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::ObserveCopiedGeometryLayout(a);
#endif
    draw_bindings_.Topology(cl_.Get(), PrimitiveTopology(a));
    if (a.index_count) {
        uint32_t ibytes = a.index_count * (a.index16 ? 2 : 4);
        if (!resident && !borrowed && !ib.cpu) ib = Upload(ibytes, 4);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(!resident&&!borrowed&&!ib.cpu)temp_recomp::ObservedDrawSkip(temp_recomp::InputDrawReason::IndexUpload);
#endif
        if (!resident&&!borrowed&&!ib.cpu) return;
        if(!resident && !borrowed)std::memcpy(ib.cpu,a.index_src,ibytes);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(!resident && !borrowed)temp_recomp::ConsumedInput(6,{uint32_t(a.index16),a.index_count,0},{static_cast<const uint8_t*>(ib.cpu),ibytes});
#endif
        D3D12_INDEX_BUFFER_VIEW ibv{borrowed?direct+borrowed->Storage().IndexOffset():resident?resident->arena->gpu+resident->slice->Offset()+resident->storage.IndexOffset():ib.gpu, ibytes, a.index16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT};
        cl_->IASetIndexBuffer(&ibv);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        draw([&](auto& commands){commands.DrawIndexedInstanced(a.index_count, 1, 0, a.native_fetch?0:a.base_vertex, 0);temp_recomp::ObservedDrawIssued(true);});
#else
        draw([&](auto& commands){commands.DrawIndexedInstanced(a.index_count, 1, 0, a.native_fetch?0:a.base_vertex, 0);});
#endif
    } else {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        draw([&](auto& commands){commands.DrawInstanced(a.draw_count, 1, 0, 0);temp_recomp::ObservedDrawIssued(false);});
#else
        draw([&](auto& commands){commands.DrawInstanced(a.draw_count, 1, 0, 0);});
#endif
    }
}

// calls the extension's EndDraw on every return from Draw once made
struct DrawEnd {
    Extension* e;
    ~DrawEnd() {
        if (e) e->EndDraw();
    }
};

// Assemble, timed and counted
template<bool Timed>
bool D3D12Backend::AssembleDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count,
                                const uint8_t* indices, Assembled& a, const VertexBuffer* host0) {
    using Clock = temp_recomp::StaticDiagnosticClock<PerfClock, Timed>;
    auto perf_t = Clock::Start();
    bool assembled = Assemble(vertex_memory_, s, prim, start, count, indices, a, host0);
    Clock::Add(g_perf.assemble, perf_t);
    g_perf.verts += a.vertex_count;
    g_perf.raw += a.vertices.empty();
    return assembled;
}

void D3D12Backend::SkippedDraw(const State& s, uint32_t prim, uint32_t count, const char* why) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::ObservedDrawSkip(std::strcmp(why,"nothing to assemble")==0?temp_recomp::InputDrawReason::AssemblyEmpty:std::strcmp(why,"no target")==0?temp_recomp::InputDrawReason::MissingTarget:std::strcmp(why,"no shader")==0?temp_recomp::InputDrawReason::MissingShader:std::strcmp(why,"no pipeline")==0?temp_recomp::InputDrawReason::MissingPipeline:temp_recomp::InputDrawReason::UnreportedReturn);
#endif
    if(native_recording_)native_recording_->Fail(why);
    if (cap_) {
        fprintf(cap_, "%04u draw skipped, %s: rt %08X prim %u count %u vs %08X ps %08X\n", cap_i_++, why, s.rt.data, prim,
                count, s.vs_handle, s.ps ? s.ps->handle : 0);
    }
    LOG_FIRST(16, "d3d12: draw skipped, %s: rt %08X prim %u count %u vs %08X", why, s.rt.data, prim, count, s.vs_handle);
}

void D3D12Backend::Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) {
    DrawImpl(s, prim, start, count, indices, nullptr);
}
void D3D12Backend::DrawHostVertices(const State& s, uint32_t prim, uint32_t count, const VertexBuffer& vertices) {
    g_perf.host_draws++;
    g_perf.host_bytes += vertices.bytes;
    DrawImpl(s, prim, 0, count, nullptr, &vertices);
}
void D3D12Backend::DrawImpl(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices,
                          const VertexBuffer* host0,const OwnedGeometry& geometry) {
    if (upload_reuse_fence_) [[unlikely]] ReuseCompletedStagingAtDraw();
    device_work_dirty_=true;
    if (PerfTimingOn()) DrawImplTimed<true>(s, prim, start, count, indices, host0,geometry);
    else DrawImplTimed<false>(s, prim, start, count, indices, host0,geometry);
}
template<bool Timed>
void D3D12Backend::DrawImplTimed(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices,
                          const VertexBuffer* host0,const OwnedGeometry& owner) {
    const auto* geometry = owner.get();
    if (strip_batches_ && (ext_ || g_shader_hooks || cap_ || native_recording_ || draw_history_.Enabled()
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
                           || temp_recomp::ObservingConsumerInput()
#endif
                           ))
        FlushStripBatch();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::ConsumerDrawOutcome observed_outcome;
#endif
    using PerfScope = temp_recomp::StaticDiagnosticScope<PerfClock, Timed>;
    bool targets_validated = false;
    {
        PerfScope perf_validation{g_perf.validation};
        if (!UsesSourceStateTables()) {
            if (count) {
                ValidateNativeVertexBinding(s);
                ValidateNativeResources(s);
                if (!geometry) ValidateNativeStreams(s, host0 != nullptr);
                const bool supported = SupportsHostSurfaceTargets();
                ValidateNativeSurface(s.rt, supported);
                ValidateNativeSurface(s.zs, supported, true);
                // Bind the same value-captured surfaces without repeating
                // their input checks. Extensions keep validation at each use.
                targets_validated = !ext_;
            } else {
                ValidateNativeDrawPrograms(s);
            }
        }
        if(HasNativeVertexLayout(s)&&!SupportsHostVertexLayouts())throw std::logic_error("Backend extension lacks native vertex layouts");
        if(HasNativeVertexProgram(s)&&!SupportsHostVertexPrograms())throw std::logic_error("Backend extension lacks native vertex programs");
        if(s.fixed_pixel&&!SupportsHostFixedPixels())throw std::logic_error("Backend extension lacks native fixed pixel stages");
        if(HasNativePixelCombiner(s)&&!SupportsHostPixelCombiners())throw std::logic_error("Backend extension lacks native pixel combiners");
    }
    TEMP_XBE_ZONE("Native D3D12 Draw");
    TEMP_RECOMP_DRAW_PHASE_SAMPLE();
    PerfScope perf_draw{g_perf.draw};
    g_perf.draws++;
    if (cap_) CapStep(s.rt);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (DepthCopy(s)){temp_recomp::ObservedDrawSkip(temp_recomp::InputDrawReason::DepthAlias);if(native_recording_)native_recording_->Fail("Unrecorded native depth-alias draw");return;}
#else
    if (DepthCopy(s)){if(native_recording_)native_recording_->Fail("Unrecorded native depth-alias draw");return;}
#endif
    DrawEnd draw_end{ext_};
    if (ext_) ext_->BeginDraw(s);
    Assembled& assembled = asm_;
    if (!geometry&&!AssembleDraw<Timed>(s, prim, start, count, indices, assembled, host0)) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        temp_recomp::ObservedDrawSkip(temp_recomp::InputDrawReason::AssemblyEmpty);
#endif
        if (count) SkippedDraw(s, prim, count, "nothing to assemble");
        return;
    }
    std::shared_ptr<const D3D12GeometryResource>resident;
    std::shared_ptr<const temp_recomp::GeometryRecord>cpu_geometry;
    bool observing_inputs=false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    observing_inputs=temp_recomp::ObservingConsumerInput();
#endif
    auto native=geometry ? geometry->Resource() : std::shared_ptr<const temp_recomp::GeometryResource>{};
    const auto* borrowed = dynamic_cast<const temp_recomp::QueuedPageGeometry*>(native.get());
    if (borrowed && (cap_ || native_recording_ || observing_inputs || draw_history_.Enabled())) {
        temp_recomp::NativeRecording::InternalScope internal(native_recording_.get());
        cpu_geometry = geometry->Readback();
        borrowed = nullptr;
    }
    if(native && !borrowed && !cpu_geometry){
        resident=std::dynamic_pointer_cast<const D3D12GeometryResource>(std::move(native));RetainGeometryResource(resident);
#if TEMP_RECOMP_ORDERED_GPU_GEOMETRY
        if(resident->ordered_work)PrepareOrderedGeometry(resident);
#endif
        bool needs_cpu=cap_||native_recording_;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        needs_cpu|=temp_recomp::ObservingConsumerInput();
#endif
        if(needs_cpu){temp_recomp::NativeRecording::InternalScope internal(native_recording_.get());cpu_geometry=geometry->Readback();}
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(temp_recomp::ObservingConsumerInput())resident.reset(); // Actual copied inputs remain observable.
#endif
    }
    const Assembled& a=cpu_geometry?cpu_geometry->View():resident?resident->Storage().Shape():geometry?geometry->View():assembled;
    if(geometry){g_perf.verts+=a.vertex_count;g_perf.raw+=!(resident?resident->Storage().Converted():geometry->Converted());}
    if(native_recording_)native_recording_->BeforeDraw(s,a,count);
    // past the ring every upload is a buffer of its own: seconds lost on a frame that draws a whole level once
    if (temp_recomp::UploadArenaNeedsDrain(demand_uploads_,CurrentFrame().upload_spilled,CurrentFrame().used,CurrentFrame().capacity)) {
        Frame& f = CurrentFrame();
        f.grow_to = std::max(f.grow_to, temp_recomp::UploadArenaGrowth(upload_budget_, f.capacity, f.capacity + 1));
        Submit(true, GpuWaitReason::UploadDrain);
    }
    TEMP_RECOMP_DRAW_PHASE(Targets);
    {
        PerfScope perf_targets{g_perf.tgt};
        if (!BindTargets(s, targets_validated)) return SkippedDraw(s, prim, count, "no target");
        if (ext_ && ext_->Bound(*this, s, bound_rt_, bound_ds_, a.pretransformed) && !BindTargets(s)) {
            return SkippedDraw(s, prim, count, "no target");
        }
    }

#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    temp_recomp::ConsumedNativePrograms(s);
#endif
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(bound_rt_)SnapshotInputDestination(*bound_rt_);
    if(bound_ds_)SnapshotInputDestination(*bound_ds_);
#endif
    TEMP_RECOMP_DRAW_PHASE(VertexShader);
    // vertex shader
    DrawShaders sh;
    const auto f24_active = [&] {
        return bound_ds_ && bound_ds_->depth_storage == DXGI_FORMAT_R32G8X24_TYPELESS && Pipeline(s).depth_enabled;
    };
    {
        PerfScope perf_pso{g_perf.pso};
        if(diag::Perf()){if(HasNativeVertexLayout(s))++g_perf.native_vertex_layout_draws;else ++g_perf.source_vertex_layout_draws;}
        sh = ClassifyShaders(s, a, count, Pipeline(s).depth_enabled != 0,UsesProgrammableVertexShader(s)?nullptr:&FixedVertex(s));
        sh.f24 = f24_active();
        sh.f24_rhw = UsesF24RhwPosition(s, a);
        if (sh.prog) {
            EnsureProgramHash(s);
            if(HasNativeVertexProgram(s))++g_perf.native_vertex_program_draws;else ++g_perf.source_vertex_program_draws;
        }
        if(!full_vertex_constant_reference_&&!ext_&&!g_shader_hooks&&HasNativeVertexProgram(s)){const auto*layout=s.vs->native_program->ConstantLayout();if(layout&&layout->Packed())sh.vc_layout=layout;}
        const auto unit_inputs = a.unit_converted_inputs;
        if (unit_inputs && sh.prog && !sh.vc_layout && !a.pretransformed &&
            a.topology == Topology::Triangles && HasNativeVertexProgram(s) &&
            !full_vertex_constant_reference_ && !ext_ && !g_shader_hooks &&
            !cap_ && !native_recording_ && !draw_history_.Enabled() && !observing_inputs) {
            const auto& program = s.vs->native_program;
            const auto* layout = program->ConstantLayout();
            if (layout && layout->Reads().relative) {
                if (bounded_vertex_program_.get() != program.get()) {
                    bounded_vertex_constants_ = BoundedVertexConstants::Inspect(*program);
                    bounded_vertex_program_ = program;
                }
                if (bounded_vertex_constants_ && bounded_vertex_constants_->Accepts(unit_inputs, s.vsc)) {
                    sh.bounded_bank = &*bounded_vertex_constants_;
                    sh.vc_layout = &sh.bounded_bank->Layout();
                }
            }
        }
        sh.vkey = VertexKey(s, a, sh);
        EnsureVertexShader(s, a, sh);
    }
    TEMP_RECOMP_DRAW_PHASE(TextureBinding);
    // stage textures, then the pixel shader made for them
    DrawTextures stages;
    if (!BindStageTexturesAndTargets<Timed>(s, stages, targets_validated)) return SkippedDraw(s, prim, count, "no target");
    const bool draw_f24 = f24_active();
    if (draw_f24 != sh.f24) {
        sh.f24 = draw_f24;
        sh.vkey = VertexKey(s, a, sh);
        EnsureVertexShader(s, a, sh);
    }
    sh.f24_bias = sh.f24 && a.topology == Topology::Triangles && Pipeline(s).depth_bias_enabled;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(temp_recomp::ObservingConsumerInput()){
        auto&scope=*temp_recomp::consumer_input_scope;
        for(uint32_t stage=0;stage<4;++stage){const auto id=ConsumedTextureResource(stages.res[stage]);SnapshotInputResource(stages.res[stage],D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,stages.rt[stage]?1u:0u,stages.rt[stage]);scope.sink->Note(scope.ticket,7,{stage,id,uint32_t(stages.rt[stage]),0},{});}
    }
#endif
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING && TEMP_RECOMP_ORDERED_GPU_GEOMETRY && TEMP_RECOMP_NATIVE_INDEXED_PACKER
    // Texture readers, target backing access and ordered work run above
    // while enrolled. Pipeline setup and recording below use owned inputs.
    std::optional<temp_recomp::GuestWriteQuiescence::NoGuestAccess> owned_commands;
    if (ordered_geometry_hardware_ && temp_recomp::IndexedSharedUploadEnabled() &&
        geometry && !ext_ && !g_shader_hooks && !UsesSourceStateTables() && !cap_ &&
        !native_recording_ && !draw_history_.Enabled() && !observing_inputs &&
        SurfaceDescribed((bound_rt_ ? s.rt : s.zs).native))
        owned_commands.emplace();
#endif
    TEMP_RECOMP_DRAW_PHASE(Pipeline);
    PsoKey k;
    std::optional<PixelKey> pk;
    ID3D12PipelineState* pso = nullptr;
    {
        PerfScope perf_pso{g_perf.pso};
        const auto* program = HasNativePixelCombiner(s) ? s.ps->native_combiner.get() : nullptr;
        const auto& blending = Pipeline(s);
        sh.signed_source = bound_rt_ && blending.blend_enabled &&
            (blending.blend_operation == gpu::BlendOperation::AddSigned ||
             blending.blend_operation == gpu::BlendOperation::ReverseSubtractSigned);
        const bool reusable = (program || !s.ps) && !pixel_source_ &&
            !ext_ && !g_shader_hooks && !cap_ && !draw_history_.Enabled();
        NativePixelShaderInputs inputs;
        if (reusable) inputs = NativePixelShaderInputs(s, stages.info, sh, program);
        if (!reusable || !native_pixel_selection_.Load(inputs, sh)) {
            auto& key = pk.emplace(Pixel(s, stages.info));
            key.quad = sh.quad;
            key.signed_source = sh.signed_source;
            sh.pkey = PixelShaderKey(key);
            if (sh.f24) sh.pkey ^= sh.f24_bias ? 0x4632345053424941ull : 0x4632345053444550ull;
            EnsurePixelShader(key, sh, program, key.native_fixed_key ? NativeFixedPixelProgram(s) : nullptr);
            if (reusable && sh.ps_code) native_pixel_selection_.Store(inputs, sh);
        }
        if (!sh.vs_code || !sh.ps_code) return SkippedDraw(s, prim, count, "no shader");
        signed_draw_ = sh.signed_source;
        BuildPipelineKey(s, a, sh.vh, sh.ph, k);
        pso = EnsurePipeline(k, sh.vs_code, sh.ps_code);
    }
    if (!pso) return SkippedDraw(s, prim, count, "no pipeline");
    Target* const signed_target = std::exchange(signed_draw_, false) ? bound_rt_ : nullptr;
    if (signed_target) {
        if (native_recording_) native_recording_->Fail("Unrecorded signed blend draw");
        EnterSignedBlend(*signed_target, bound_ds_);
    }
    draw_bindings_.Pipeline(cl_.Get(), pso);

    TEMP_RECOMP_DRAW_PHASE(Constants);
    // constants
    GuestExtent size = BoundExtent(bound_rt_ ? s.rt : s.zs);
    if (const auto [sx, sy] = s.surface_clip.samples; sx != 1 || sy != 1) [[unlikely]] {
        size.w /= sx;
        size.h /= sy;
    }
    DrawConstants c;
    const bool batch_strip = strip_batches_ && geometry && !resident && !borrowed && !cpu_geometry && !signed_target &&
        !ext_ && !g_shader_hooks && !cap_ && !native_recording_ && !draw_history_.Enabled() &&
        !observing_inputs && !k.scaled_line && StripBatch::Eligible(a) &&
        (!StripBatch::SequentialQuad(a) || !visibility_reports_.HasOpenSegment());
    { PerfScope perf_consts{g_perf.consts}; UploadConstants(s, sh, k, stages, size, c, batch_strip); }
    TraceNativeView(frame_,s,a,sh.vkey,bound_rt_?bound_rt_->w:bound_ds_->w,bound_rt_?bound_rt_->h:bound_ds_->h);
    if(draw_history_.Enabled())draw_history_.Draw(frame_,s,a,prim,count,sh.vkey,sh.pkey,c,[&](bool vertex){
        if (vertex) return DrawVertexShaderSource(s, a, sh);
        return DrawPixelShaderSource(*pk,sh,HasNativePixelCombiner(s)?s.ps->native_combiner.get():nullptr,pk->native_fixed_key?NativeFixedPixelProgram(s):nullptr, PixelArithmetic());
    });

    if (cap_) {
        CaptureDraw(s, prim, count, k, c, stages);
        EndDrawCapture(s, a, count, c);
        CaptureShaders(s, a, sh, *pk);
    }

    TEMP_RECOMP_DRAW_PHASE(Views);
    // texture views and samplers, viewport and scissor, blend factor and stencil reference
    temp_recomp::ScissorCoverage scissor;
    {
        PerfScope perf_views{g_perf.views};
        if(!resident&&!observing_inputs&&geometry&&geometry->Publication())resident=CreateGeometryResource(*geometry);
        // Real bytecode declares no t0..t3/s0..s3 requirements. Preserve all
        // target/image preparation,shader code,constants,geometry and order.
        bool unused=!ext_&&!g_shader_hooks&&!cap_&&!native_recording_&&!sh.vs_texture_tables&&!sh.ps_texture_tables;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        unused=unused&&!temp_recomp::ObservingConsumerInput();
#endif
        if(unused)++unused_texture_table_draws_;
        else SetTextureViewsAndSamplers<Timed>(s,a,stages,resident?std::optional<bool>(resident->UnitCoordinates()):borrowed?std::optional<bool>(borrowed->UnitCoordinates()):std::nullopt);
        {
            PerfScope dynamic{g_perf.view_dynamic};
            SetViewportScissor(s,size,scissor);
            // Extensions and render observers retain the complete state publication.
            if (pipeline_source_ || ext_ || g_shader_hooks || cap_ ||
                native_recording_ || draw_history_.Enabled()) {
                SetBlendFactorStencilRef(s);
            } else {
                temp_recomp::RecordD3D12DrawDynamic(draw_bindings_, cl_.Get(), s.pipeline_dynamic,
                    temp_recomp::RequiredD3D12DrawDynamic(k));
            }
        }
    }

    TEMP_RECOMP_DRAW_PHASE(Geometry);
    // geometry
    // Texture/debug readbacks may retire a frame after the first validation.
    // Retain again in the current reclamation epoch immediately before IA use.
    {
        PerfScope perf_geom{g_perf.geom};
        if (resident) {
            FlushStripBatch();
            RetainGeometryResource(resident);
        }
        RecordFeedbackDraw(s, sh, a, size, scissor, geometry && !resident && !borrowed && !batch_strip);
        if (!batch_strip || resident || !QueueStrip(owner, scissor, k, pso, sh))
            // F24 can substitute a host input format in the pipeline key.
            DrawGeometry(a, &scissor, resident.get(), k.dsv_format != DXGI_FORMAT_D32_FLOAT_S8X24_UINT, borrowed);
    }
    if (signed_target) ExitSignedBlend(*signed_target);
    TEMP_RECOMP_DRAW_PHASE(Finish);
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING && TEMP_RECOMP_ORDERED_GPU_GEOMETRY && TEMP_RECOMP_NATIVE_INDEXED_PACKER
    owned_commands.reset();
#endif
    if(native_recording_)native_recording_->AfterDraw();
    if (cap_ && bound_rt_ && ProbeTarget(*bound_rt_, false)) ProbeCover(k, sh, a, pso, scissor);
}

void D3D12Backend::ClearTarget(Target& t, const State& s, const ClearArgs& c,
                               temp_recomp::D3D12TargetClearRects& scratch) {
    const auto& v = s.viewport;
    const auto rectangles = scratch.Project({t.gw, t.w, uint32_t(t.dx * 2)}, {t.gh, t.h},
        {v.x, v.y, v.w, v.h}, c.count, c.rects);
    if (t.depth) {
        const auto flags = temp_recomp::SelectD3D12DepthClear(t.depth_storage,
            (c.flags & kClearZ) != 0, (c.flags & kClearStencil) != 0);
        if (!flags) return;
        Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        temp_recomp::RecordD3D12DepthClear(*List(), target_views_.Depth(t.view), flags, c.z, c.stencil, rectangles);
    } else {
        // Pixels the CPU wrote before this clear must reach the target first.
        UploadCpuTargetWrites(t, s.rt);
        Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        temp_recomp::RecordD3D12ColorClear(*List(), target_views_.Color(t.view), c.color, t.range, rectangles);
    }
    t.drawn = true;
}

void D3D12Backend::Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
                         uint32_t stencil) {
    device_work_dirty_=true;
    if(!UsesSourceStateTables()){ValidateNativeSurface(s.rt,SupportsHostSurfaceTargets());ValidateNativeSurface(s.zs,SupportsHostSurfaceTargets(),true);}
    if(native_recording_)native_recording_->BeforeClear(s,flags);
    TEMP_XBE_ZONE("Native D3D12 Clear");
    PerfScope perf_clear{g_perf.clear};
    if (cap_) {
        CapStep(s.rt);
        fprintf(cap_, "%04u clear rt %08X ds %08X flags %X color %08X z %.3f\n", cap_i_++, s.rt.data, s.zs.data, flags,
                color, z);
    }
    Target* rt = (flags & kClearTarget) ? EnsureTarget(s.rt, false) : nullptr;
    Target* ds = (flags & (kClearZ | kClearStencil)) ? EnsureDepthTarget(s) : nullptr;
    uint32_t gw;
    uint32_t gh;
    ReadSurfaceExtent(rt ? s.rt : s.zs, gw, gh);
    temp_recomp::D3D12TargetClearRects scratch;
    ClearArgs c{.count = count, .rects = rects, .flags = flags, .color = color, .z = z, .stencil = stencil};
    for (Target* t : {rt, ds}) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(t)SnapshotInputDestination(*t);
#endif
        if (t) ClearTarget(*t, s, c, scratch);
    }
    if(native_recording_)native_recording_->AfterClear(s,count,rects,flags,color,z,stencil);
    if (cap_ && rt) ProbeTarget(*rt, true);
}

// CopyRects' guest lists: src_rects RECTs, dst_points POINTs, all int32
constexpr uint32_t kGuestRectBytes = 16;
constexpr uint32_t kRectLeft = 0;
constexpr uint32_t kRectTop = 4;
constexpr uint32_t kRectRight = 8;
constexpr uint32_t kRectBottom = 12;
constexpr uint32_t kGuestPointBytes = 8;
constexpr uint32_t kPointX = 0;
constexpr uint32_t kPointY = 4;

struct GuestRect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

struct GuestPoint {
    int32_t x;
    int32_t y;
};

GuestRect ReadGuestRect(uint32_t rects, uint32_t i, const temp_recomp::D3D12GuestMemory& guest) {
    uint32_t r = rects + i * kGuestRectBytes;
    GuestRect g;
    g.left = int32_t(guest.Read32(r + kRectLeft));
    g.top = int32_t(guest.Read32(r + kRectTop));
    g.right = int32_t(guest.Read32(r + kRectRight));
    g.bottom = int32_t(guest.Read32(r + kRectBottom));
    return g;
}

GuestPoint ReadGuestPoint(uint32_t points, uint32_t i, const temp_recomp::D3D12GuestMemory& guest) {
    uint32_t p = points + i * kGuestPointBytes;
    GuestPoint g;
    g.x = int32_t(guest.Read32(p + kPointX));
    g.y = int32_t(guest.Read32(p + kPointY));
    return g;
}

// a drawn copy's rect in guest pixels: the source corners and where it lands
struct DrawnRect {
    float x0 = 0;
    float y0 = 0;
    float x1 = 0;
    float y1 = 0;
    float dx = 0;
    float dy = 0;
};

// without dst_points the rect lands where it is
DrawnRect ReadDrawnRect(uint32_t src_rects, uint32_t dst_points, uint32_t i, const temp_recomp::D3D12GuestMemory& guest) {
    GuestRect g = ReadGuestRect(src_rects, i, guest);
    DrawnRect r;
    r.x0 = float(g.left);
    r.y0 = float(g.top);
    r.x1 = float(g.right);
    r.y1 = float(g.bottom);
    r.dx = r.x0;
    r.dy = r.y0;
    if (dst_points) {
        GuestPoint p = ReadGuestPoint(dst_points, i, guest);
        r.dx = float(p.x);
        r.dy = float(p.y);
    }
    return r;
}

// a guest coordinate read as unsigned, times the host scale
UINT ScaleUnsigned(int32_t v, float sc) { return UINT(uint32_t(v) * sc); }

// a drawn copy's taps round down a ratio a hair over a whole number
constexpr float kTapsSlack = 1e-3f;

// one Blit per rect: for formats that differ
void D3D12Backend::CopyByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state,
                              Target& dst_t, const CopyList& l) {
    Transition(src_res, src_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rh = target_views_.Color(dst_t.view);
    OrderedList()->OMSetRenderTargets(1, &rh, FALSE, nullptr);
    float src_scale = float(src_t.w) / src_t.gw;
    float dst_scale = float(dst_t.w) / dst_t.gw;
    bool listed = l.count && l.src_rects;
    uint32_t n = listed ? l.count : 1;
    for (uint32_t i = 0; i < n; i++) {
        float whole_w = float(std::min(src_t.gw, dst_t.gw));
        float whole_h = float(std::min(src_t.gh, dst_t.gh));
        DrawnRect r{.x0 = 0, .y0 = 0, .x1 = whole_w, .y1 = whole_h};
        if (listed) r = ReadDrawnRect(l.src_rects, l.dst_points, i, guest_memory_);
        if (r.x1 <= r.x0 || r.y1 <= r.y0) continue;
        D3D12_VIEWPORT vp{r.dx * dst_scale, r.dy * dst_scale, (r.x1 - r.x0) * dst_scale, (r.y1 - r.y0) * dst_scale,
                          0, 1};
        LONG right = std::min(LONG(vp.TopLeftX + vp.Width), LONG(dst_t.w));
        LONG bottom = std::min(LONG(vp.TopLeftY + vp.Height), LONG(dst_t.h));
        D3D12_RECT scissor{LONG(vp.TopLeftX), LONG(vp.TopLeftY), right, bottom};
        if (scissor.right <= scissor.left || scissor.bottom <= scissor.top) continue;
        draw_bindings_.Viewports(cl_.Get(), 1, &vp);
        draw_bindings_.Scissors(cl_.Get(), 1, &scissor);
        float uv[4] = {r.x0 / src_t.gw, r.y0 / src_t.gh, (r.x1 - r.x0) / src_t.gw, (r.y1 - r.y0) / src_t.gh};
        uint32_t taps = uint32_t(std::ceil(std::max(src_scale / dst_scale, 1.0f) - kTapsSlack));
        float mul = 1 / dst_t.range;
        BlitOptions o{.alpha = true, .taps = taps, .mul = mul, .rtv = dst_t.fmt};
        Blit(src_res, src_t.fmt, uv, o);
    }
    dst_t.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}

// Past this many host texels a console texel, a draw shrinking a target reads its console pixel average: each
// tap over the target itself costs (k * 1.5)^2 samples (121 at 7x), over the average nine.
constexpr float kAverageWideMin = 2.0f;
constexpr size_t kAveragedSources = 16;

// t averaged over each console pixel (and the widened frame's), made again only after t was written to;
// t.res itself when no average can be made
ID3D12Resource* D3D12Backend::ShrunkSource(Target& t, int stage, DrawTextures& stages) {
    ID3D12Resource* const full = t.res.Get();
    if (ext_ || t.depth || stages.wide[stage] <= kAverageWideMin) return full;
    const uint32_t w = std::max(1u, uint32_t(std::lround(t.gw + 2 * t.dx))), h = std::max(1u, t.gh);
    if (t.down) {
        const auto d = t.down->GetDesc();
        if (d.Width != w || d.Height != h || d.Format != t.fmt) {
            CurrentFrame().garbage.push_back(std::move(t.down));
            t.down_srv_source = {};
            t.down_from = nullptr;
        }
    }
    if (!t.down) {
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        auto desc = Texture2DDesc(t.fmt, w, h);
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&t.down)))) {
            LOG_FIRST(4, "d3d12: no console pixel average for target %08X, its draws read all of it", t.data);
            return full;
        }
        t.down_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        t.down_srv_source = {};
        t.down_from = nullptr;
    }
    const bool listed = std::find(averaged_sources_.begin(), averaged_sources_.end(), full) != averaged_sources_.end();
    if (t.down_from != full || !listed) {
        if (!target_views_.HasRoom(false)) return full;
        // bilinear taps two texels apart cover the box, as the presented frame's (16 at 7x)
        const float ratio = std::max(float(t.w) / float(w), float(t.h) / float(h));
        const uint32_t taps = uint32_t(std::ceil(std::max(ratio * 0.5f, 1.0f) - kTapsSlack));
        const float uv[4] = {0, 0, 1, 1};
        const auto blit = PrepareBlit(uv, {.alpha = true, .taps = taps, .rtv = t.fmt});
        if (!blit.pipeline) return full;
        // a title's open occlusion count must not see it
        const auto counting = visibility_reports_.SuspendCapture(OrderedList());
        Transition(t.down.Get(), t.down_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        Transition(full, t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const D3D12_CPU_DESCRIPTOR_HANDLE rh = target_views_.BorrowColor();
        dev_->CreateRenderTargetView(t.down.Get(), nullptr, rh);
        SetBlitTarget(rh, w, h);
        RecordBlit(full, t.fmt, blit);
        if (counting.value)
            visibility_reports_.ResumeCapture(counting, OrderedList(), fence_->GetCompletedValue(),
                [&](uint64_t value) { WaitFence(value, GpuWaitReason::DeviceFence); });
        t.down_from = full;
        if (!listed) {
            if (averaged_sources_.size() >= kAveragedSources) averaged_sources_.erase(averaged_sources_.begin());
            averaged_sources_.push_back(full);
        }
    }
    Transition(t.down.Get(), t.down_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    stages.sources[stage] = &t.down_srv_source;
    stages.averaged[stage] = true;
    return t.down.Get();
}

// The console's signed blend equations (D3DBLENDOP_ADDSIGNED, D3DBLENDOP_REVSUBTRACTSIGNED) read the fragment's
// bytes as two's complement, ignore both blend factors, and add or subtract that to or from the target's unsigned
// bytes with the result clamped to 0 to 255 (hardware captures of the nxdk pgraph tests, xemu issue 996). Midnight
// Club 3 counts its headlight volumes' faces with them: alpha 1.0 is -1, one step per face. A float copy of the
// target holds the sum below 0 and above 1; the pixel shader makes the signed source (PixelKey::signed_source), the
// draw blends ONE/ONE on the copy, and the copy is written back clamped, so every other reader sees the console's
// bytes. Fragments of one draw on one pixel are not clamped between each other.
void D3D12Backend::EnterSignedBlend(Target& t, Target* depth) {
    if (t.depth || t.fmt != kBgra) throw std::runtime_error("Signed blending needs a 32-bit colour target");
    constexpr DXGI_FORMAT kSigned = kSignedBlendFormat;
    if (t.signed_copy) {
        const auto d = t.signed_copy->GetDesc();
        if (d.Width != t.w || d.Height != t.h) CurrentFrame().garbage.push_back(std::move(t.signed_copy));
    }
    if (!t.signed_copy) {
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        auto desc = Texture2DDesc(kSigned, t.w, t.h);
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&t.signed_copy))))
            throw std::runtime_error("Signed blend copy could not be made");
        t.signed_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    }
    auto* const unpack = EnsureFullscreenPipeline(temp_recomp::D3D12FullscreenPass::SignedFromBytes, kSigned);
    if (!unpack || !target_views_.HasRoom(false)) throw std::runtime_error("Signed blend copy could not be bound");
    // a title's open occlusion count sees the draw, not the copy
    const auto counting = visibility_reports_.SuspendCapture(OrderedList());
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(t.signed_copy.Get(), t.signed_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_CPU_DESCRIPTOR_HANDLE rh = target_views_.BorrowColor();
    dev_->CreateRenderTargetView(t.signed_copy.Get(), nullptr, rh);
    SetBlitTarget(rh, t.w, t.h);
    const uint32_t slot = AllocSrvSlots(1);
    temp_recomp::WriteD3D12FullscreenTexture(*dev_.Get(), t.res.Get(), t.fmt, srv_addresses_.Cpu(slot));
    DrawFullScreen(unpack, Upload(256, 256).gpu, slot);
    if (counting.value)
        visibility_reports_.ResumeCapture(counting, OrderedList(), fence_->GetCompletedValue(),
            [&](uint64_t value) { WaitFence(value, GpuWaitReason::DeviceFence); });
    if (depth) Transition(depth->res.Get(), depth->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    const D3D12_CPU_DESCRIPTOR_HANDLE dh = depth ? target_views_.Depth(depth->view) : D3D12_CPU_DESCRIPTOR_HANDLE{};
    OrderedList()->OMSetRenderTargets(1, &rh, FALSE, depth ? &dh : nullptr);
    // the draw's own viewport and scissor are set after this
    bound_rt_ = &t;
    bound_ds_ = depth;
}

void D3D12Backend::ExitSignedBlend(Target& t) {
    auto* const pack = EnsureFullscreenPipeline(temp_recomp::D3D12FullscreenPass::BytesFromSigned, t.fmt);
    if (!pack) throw std::runtime_error("Signed blend copy could not be written back");
    const auto counting = visibility_reports_.SuspendCapture(OrderedList());
    Transition(t.signed_copy.Get(), t.signed_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    SetBlitTarget(target_views_.Color(t.view), t.w, t.h);
    const uint32_t slot = AllocSrvSlots(1);
    temp_recomp::WriteD3D12FullscreenTexture(*dev_.Get(), t.signed_copy.Get(), kSignedBlendFormat,
                                            srv_addresses_.Cpu(slot));
    DrawFullScreen(pack, Upload(256, 256).gpu, slot);
    if (counting.value)
        visibility_reports_.ResumeCapture(counting, OrderedList(), fence_->GetCompletedValue(),
            [&](uint64_t value) { WaitFence(value, GpuWaitReason::DeviceFence); });
    t.drawn = true;
}

// one CopyTextureRegion per rect, clamped to both targets
void D3D12Backend::CopyByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state,
                                Target& dst_t, const CopyList& l) {
    Transition(src_res, src_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dl{dst_t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION sl{src_res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    float dst_scale = float(dst_t.w) / dst_t.gw;
    bool listed = l.count && l.src_rects;
    uint32_t n = listed ? l.count : 1;
    for (uint32_t i = 0; i < n; i++) {
        D3D12_BOX b{0, 0, 0, std::min(src_t.w, dst_t.w), std::min(src_t.h, dst_t.h), 1};
        uint32_t dx = 0;
        uint32_t dy = 0;
        if (listed) {
            GuestRect r = ReadGuestRect(l.src_rects, i, guest_memory_);
            b.left = ScaleUnsigned(r.left, dst_scale);
            b.top = ScaleUnsigned(r.top, dst_scale);
            b.right = std::min(ScaleUnsigned(r.right, dst_scale), src_t.w);
            b.bottom = std::min(ScaleUnsigned(r.bottom, dst_scale), src_t.h);
            dx = b.left;
            dy = b.top;
            if (l.dst_points) {
                GuestPoint p = ReadGuestPoint(l.dst_points, i, guest_memory_);
                dx = ScaleUnsigned(p.x, dst_scale);
                dy = ScaleUnsigned(p.y, dst_scale);
            }
        }
        if (b.right <= b.left || b.bottom <= b.top || dx >= dst_t.w || dy >= dst_t.h) continue;
        b.right = std::min<UINT>(b.right, b.left + dst_t.w - dx);
        b.bottom = std::min<UINT>(b.bottom, b.top + dst_t.h - dy);
        OrderedList()->CopyTextureRegion(&dl, dx, dy, 0, &sl, &b);
    }
    dst_t.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}

DrawnRect ReadHostDrawnRect(CopyRegions l,uint32_t i){
    const auto&r=l.rects[i];DrawnRect out{float(r.left),float(r.top),float(r.right),float(r.bottom),float(r.left),float(r.top)};
    if(!l.points.empty()){out.dx=float(l.points[i].x);out.dy=float(l.points[i].y);}return out;
}
void D3D12Backend::CopyHostByDraw(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state,
                              Target& dst_t, CopyRegions l) {
    Transition(src_res, src_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rh = target_views_.Color(dst_t.view);
    OrderedList()->OMSetRenderTargets(1, &rh, FALSE, nullptr);
    float src_scale = float(src_t.w) / src_t.gw;
    float dst_scale = float(dst_t.w) / dst_t.gw;
    bool listed = !l.rects.empty();
    uint32_t n = listed ? uint32_t(l.rects.size()) : 1;
    for (uint32_t i = 0; i < n; i++) {
        float whole_w = float(std::min(src_t.gw, dst_t.gw));
        float whole_h = float(std::min(src_t.gh, dst_t.gh));
        DrawnRect r{.x0 = 0, .y0 = 0, .x1 = whole_w, .y1 = whole_h};
        if (listed) r = ReadHostDrawnRect(l, i);
        if (r.x1 <= r.x0 || r.y1 <= r.y0) continue;
        D3D12_VIEWPORT vp{r.dx * dst_scale, r.dy * dst_scale, (r.x1 - r.x0) * dst_scale, (r.y1 - r.y0) * dst_scale,
                          0, 1};
        LONG right = std::min(LONG(vp.TopLeftX + vp.Width), LONG(dst_t.w));
        LONG bottom = std::min(LONG(vp.TopLeftY + vp.Height), LONG(dst_t.h));
        D3D12_RECT scissor{LONG(vp.TopLeftX), LONG(vp.TopLeftY), right, bottom};
        if (scissor.right <= scissor.left || scissor.bottom <= scissor.top) continue;
        draw_bindings_.Viewports(cl_.Get(), 1, &vp);
        draw_bindings_.Scissors(cl_.Get(), 1, &scissor);
        float uv[4] = {r.x0 / src_t.gw, r.y0 / src_t.gh, (r.x1 - r.x0) / src_t.gw, (r.y1 - r.y0) / src_t.gh};
        uint32_t taps = uint32_t(std::ceil(std::max(src_scale / dst_scale, 1.0f) - kTapsSlack));
        float mul = 1 / dst_t.range;
        BlitOptions o{.alpha = true, .taps = taps, .mul = mul, .rtv = dst_t.fmt};
        Blit(src_res, src_t.fmt, uv, o);
    }
    dst_t.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}
void D3D12Backend::CopyHostByRegion(const Target& src_t, ID3D12Resource* src_res, D3D12_RESOURCE_STATES& src_state,
                                Target& dst_t, CopyRegions l) {
    Transition(src_res, src_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(dst_t.res.Get(), dst_t.state, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dl{dst_t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION sl{src_res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    float dst_scale = float(dst_t.w) / dst_t.gw;
    bool listed = !l.rects.empty();
    uint32_t n = listed ? uint32_t(l.rects.size()) : 1;
    for (uint32_t i = 0; i < n; i++) {
        D3D12_BOX b{0, 0, 0, std::min(src_t.w, dst_t.w), std::min(src_t.h, dst_t.h), 1};
        uint32_t dx = 0;
        uint32_t dy = 0;
        if (listed) {
            CopyRect r = l.rects[i];
            b.left = ScaleUnsigned(r.left, dst_scale);
            b.top = ScaleUnsigned(r.top, dst_scale);
            b.right = std::min(ScaleUnsigned(r.right, dst_scale), src_t.w);
            b.bottom = std::min(ScaleUnsigned(r.bottom, dst_scale), src_t.h);
            dx = b.left;
            dy = b.top;
            if (!l.points.empty()) {
                CopyPoint p = l.points[i];
                dx = ScaleUnsigned(p.x, dst_scale);
                dy = ScaleUnsigned(p.y, dst_scale);
            }
        }
        if (b.right <= b.left || b.bottom <= b.top || dx >= dst_t.w || dy >= dst_t.h) continue;
        b.right = std::min<UINT>(b.right, b.left + dst_t.w - dx);
        b.bottom = std::min<UINT>(b.bottom, b.top + dst_t.h - dy);
        List()->CopyTextureRegion(&dl, dx, dy, 0, &sl, &b);
    }
    dst_t.drawn = true;
    bound_rt_ = bound_ds_ = nullptr;
}
void D3D12Backend::CopyHost(const Surface&src,const Surface&dst,CopyRegions regions){
    device_work_dirty_=true;
    TEMP_XBE_ZONE("Native D3D12 host copy");PerfScope perf_copy{g_perf.copy};
    if(!SupportsHostCopies()||!ValidHostCopyRegions(regions))throw std::invalid_argument("Unsupported native surface copy");
    if((SurfaceDescribed(src.native)&&!ValidSurfaceDescription(src.native))||(SurfaceDescribed(dst.native)&&!ValidSurfaceDescription(dst.native)))throw std::invalid_argument("Invalid native copy surface");
    if(!UsesSourceStateTables()){ValidateNativeSurface(src,SupportsHostSurfaceTargets());ValidateNativeSurface(dst,SupportsHostSurfaceTargets());}
    Target*from=FindTarget(src,false);
    const bool captured_cpu=temp_recomp::CanCopySurfaceStorage(src.storage,dst.storage);
    const bool cpu=captured_cpu||(surface_copy_source_&&surface_copy_source_->CanCopy(src,dst));
    const bool native_gpu=SurfaceDescribed(src.native)&&!src.header&&!SurfaceStorageBound(src.storage)&&from&&!cpu;
    if(native_recording_&&from&&(from->drawn||native_gpu))native_recording_->BeforeCopy(src,dst);
    if(!from||(!from->drawn&&!native_gpu)){
        if(!cpu){++g_perf.native_copy_skips;if(regions.behavior&CopyIgnoreIncompatible)return;throw std::runtime_error("Native CPU surface copy unsupported");}
        const bool copied=captured_cpu?temp_recomp::CopySurfaceStorage(src.storage,dst.storage,regions):surface_copy_source_->Copy(src,dst,regions);
        if(!copied){++g_perf.native_copy_skips;throw std::runtime_error("Native CPU surface copy rejected");}
        if(captured_cpu){MarkDirtyData(dst.storage.image.identity);for(auto&entry:textures_)if(uint32_t(entry.first)==dst.storage.image.identity)entry.second.SetUsageFrame(0);}
        ++g_perf.native_cpu_copies;if(auto*target=FindTarget(dst,false))UploadTarget(*target,dst);return;
    }
    if (SurfaceDescribed(src.native) && !src.header) UploadCpuTargetWrites(*from, src);
    Resolve(*from);
    auto* to = EnsureTarget(dst, false);
    if (!to || from == to) {
        ++g_perf.native_copy_skips;
        if (!to && !ext_ && SurfaceDescribed(dst.native))
            throw std::runtime_error("Native GPU surface copy destination unavailable");
        return;
    }
    if(regions.rects.empty()&&(regions.behavior&CopyGpuWholeAtOrigin))regions.points={};
    CopyRect whole;
    if(regions.rects.empty()&&!regions.points.empty()){
        whole={0,0,int32_t(from->gw),int32_t(from->gh)};
        for(const auto&point:regions.points){CopyRegions one{{&whole,1},{&point,1}};
            if(from->fmt!=to->fmt)CopyHostByDraw(*from,from->res.Get(),from->state,*to,one);else CopyHostByRegion(*from,from->res.Get(),from->state,*to,one);}
    }else{
        if(from->fmt!=to->fmt)CopyHostByDraw(*from,from->res.Get(),from->state,*to,regions);
        else CopyHostByRegion(*from,from->res.Get(),from->state,*to,regions);
    }
    if(native_recording_)native_recording_->AfterCopy(src,dst,regions);
    ++g_perf.native_gpu_copies;
    if(cap_){char name[40];snprintf(name,sizeof(name),"%04u_native_copy_%08X",cap_i_,to->data);CapSave(*to,name);}
}

bool D3D12Backend::CopyGuestSurface(const Surface& src, const Surface& dst, uint32_t count,
                                  uint32_t rects, uint32_t points) {
    TextureDesc from, to;
    if (!DescribeGuestTexture(src.header, from) || !DescribeGuestTexture(dst.header, to)) return false;
    if (!temp_recomp::xbox_texture::CopyLegacySurface(from, to, count, rects, points,
            [this](uint32_t address) { return guest_memory_.Read32(address); },
            [this](uint32_t address) { return guest_memory_.Map(address); })) return false;

    // The original dirty publication reads Data after the copy. Keep this order
    // for aliased guest ranges that overlap the destination header.
    MarkDirtyData(guest_memory_.ResolvePhysical(guest_memory_.Read32(dst.header + 4)));
    return true;
}

void D3D12Backend::Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects,
                        uint32_t dst_points) {
    device_work_dirty_=true;
    TEMP_XBE_ZONE("Native D3D12 Copy");
    ++g_perf.reference_copies;
    PerfScope perf_copy{g_perf.copy};
    Target* src_t = FindTarget(src, false);
    if (cap_) {
        const char* from = "memory";
        if (src_t) from = src_t->drawn ? "target" : "idle target";
        fprintf(cap_, "%04u copy %08X %s to %08X\n", cap_i_++, src.data, from, dst.data);
    }
    // pixels the CPU made: the copy happens in memory, textures and targets pick it up from there
    if (!src_t || !src_t->drawn) {
        bool copied;
        {
            const auto write=temp_recomp::HostWriteExclusion::AdmitUnboundedNativeStore();
            copied=CopyGuestSurface(src, dst, count, src_rects, dst_points);
        }
        if (!copied) {
            LOG_FIRST(8, "d3d12: CopyRects %08X to %08X skipped", src.data, dst.data);
        } else if (Target* dst_t = FindTarget(dst, false)) {
            UploadTarget(*dst_t, dst);
        }
        return;
    }
    Resolve(*src_t);
    Target* dst_t = EnsureTarget(dst, false);
    if (!dst_t || src_t == dst_t) return;
    CopyList l{.count = count, .src_rects = src_rects, .dst_points = dst_points};
    if (src_t->fmt != dst_t->fmt) {
        // formats differ: drawn across
        CopyByDraw(*src_t, src_t->res.Get(), src_t->state, *dst_t, l);
        return;
    }
    CopyByRegion(*src_t, src_t->res.Get(), src_t->state, *dst_t, l);
    if (cap_) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_copy_%08X", cap_i_, dst_t->data);
        CapSave(*dst_t, name);
    }
}

void D3D12Backend::ResizeSwap() {
    HWND hwnd = static_cast<HWND>(host_.WindowHandle());
    const auto mode = host_.HdrMode();
    using temp_recomp::D3D12ResizeOutcome;
    const auto resize = display_.ResizeIfNeeded(hwnd, *factory_.Get(), *dev_.Get(),
        target_views_.Display(0), target_views_.ColorStride(), mode, presents_,
        [this] {
            Submit(true, GpuWaitReason::Resize);
            for (auto& frame : frames_) {
                if (frame.fence) WaitFence(frame.fence, GpuWaitReason::Resize);
            }
        },
        [this](UINT width, UINT height) {
            return EnsureFullscreenPipeline(temp_recomp::D3D12FullscreenPass::Hdr, kHdrFormat) &&
                   SUCCEEDED(hdr_composite_.Create(*dev_.Get(), target_views_, width, height));
        },
        [this] { hdr_composite_.Release(target_views_); });
    if (!resize) return;
    const auto& result = *resize;

    if (FAILED(result.resize_error))
        LOGE("d3d12: swap-chain resize failed, HRESULT %08lX", static_cast<unsigned long>(result.resize_error));
    if (result.outcome == D3D12ResizeOutcome::Failed)
        throw std::runtime_error("could not recover the previous swap chain after resize failure");
    if (!CheckD3D12Init(result.acquire_error, "swap-chain buffer acquisition"))
        throw std::runtime_error(FAILED(result.resize_error) ? "could not reacquire the previous swap-chain buffers" :
                                                            "could not acquire resized swap-chain buffers");

    LOGR("d3d12: display buffers %u", display_.BufferCount());
    if (result.outcome == D3D12ResizeOutcome::Resized)
        ReportOutput(mode, result.output_known, result.sdr_reason, result.hdr_status);
}


// what the swap chain made of the HDR setting on the window's display: told to the UI, and the display and the outcome
// logged when either changed, so a resize that changes neither logs nothing
void D3D12Backend::ReportOutput(temp_recomp::D3D12HdrMode want, bool known, const char* why, HRESULT hr) {
    const auto& display = display_.Output().Description();
    const bool pq = display_.Output().UsesPq();
    const char* status = !display_.Hdr()   ? why
                         : pq    ? ""
                         : known ? "forced on, but this display is SDR or has HDR off in Windows"
                                 : "forced on, the display could not be queried";
    host_.PublishHdrStatus({display_.Hdr(), pq, uint32_t(std::lround(display.MaxLuminance)), status});
    char shown[256];
    if (known) {
        const RECT& r = display.DesktopCoordinates;
        snprintf(shown, sizeof(shown),
                 "d3d12: display %ls %ldx%ld, colour space %d (%s), luminance min %.4f max %.1f full frame %.1f nits",
                 display.DeviceName, r.right - r.left, r.bottom - r.top, int(display.ColorSpace),
                 temp_recomp::D3D12OutputColorName(display.ColorSpace), display.MinLuminance, display.MaxLuminance,
                 display.MaxFullFrameLuminance);
    } else {
        snprintf(shown, sizeof(shown), "d3d12: display: DXGI has no output for the window");
    }
    char made[320];
    const char* mode = kHdrModeNames[uint32_t(want)];
    if (!display_.Hdr()) {
        int n = std::min(snprintf(made, sizeof(made), "d3d12: HDR off (setting %s): %s, B8G8R8A8_UNORM swap chain",
                                  mode, why),
                         int(sizeof(made)) - 1);
        if (FAILED(hr)) snprintf(made + n, sizeof(made) - n, ", hr %08lX", (unsigned long)hr);
    } else if (display_.HdrOnSdr()) {
        snprintf(made, sizeof(made),
                 "d3d12: HDR on (setting %s): R16G16B16A16_FLOAT scRGB swap chain on a display in SDR, game white at "
                 "the display's own white",
                 mode);
    } else {
        int n = std::min(snprintf(made, sizeof(made), "d3d12: HDR on (setting %s): R16G16B16A16_FLOAT scRGB swap chain, ",
                                  mode),
                         int(sizeof(made)) - 1);
        MappingText(made + n, sizeof(made) - n);
        const auto levels = host_.HdrLevels();
        map_white_ = levels.paper_white;
        map_peak_ = levels.peak;
    }
    std::string lines = std::string(shown) + '\n' + made;
    if (lines == output_log_) return;
    output_log_ = std::move(lines);
    LOGR("%s", shown);
    LOGR("%s", made);
}

// the HDR mapping the settings and the display give now, for the log
void D3D12Backend::MappingText(char* out, size_t n) const {
    const auto levels = host_.HdrLevels();
    temp_recomp::FormatD3D12HdrMapping(out, n, levels.paper_white, levels.peak,
                                      display_.Output().Description().MaxLuminance);
}

// one face of a dumped cube texture as a 2D texture of its own
ComPtr<ID3D12Resource> D3D12Backend::CapFace(const CapTex& cube, uint32_t face) {
    const auto source = cube.res->GetDesc();
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    const auto desc = Texture2DDesc(source.Format, source.Width, source.Height);
    ComPtr<ID3D12Resource> image;
    if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&image)))) return nullptr;
    CurrentFrame().garbage.push_back(image);
    const D3D12_TEXTURE_COPY_LOCATION to{image.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    D3D12_TEXTURE_COPY_LOCATION from{cube.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
    from.SubresourceIndex = face * source.MipLevels;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Transition(cube.res.Get(), state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    List()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Transition(cube.res.Get(), state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return image;
}

void D3D12Backend::FinishCapture(const Surface& front) {
    CapStep(Surface{});
    Target* f = FindTarget(front, false);
    if (f) CapSave(*f, "final");
    // each dumped texture as the title held it: after the draws, ahead of the probe's story that ends the file
    fprintf(cap_, "textures as guest memory held them at their first bind, tex_<address>.bmp is what the draws sampled\n");
    std::string zero;
    size_t zeros = 0;
    for (auto& t : cap_tex_) {
        char name[32];
        snprintf(name, sizeof(name), "tex_%08X", t.data);
        D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        if (!t.cube) CapSave({.res = t.res.Get(), .state = &st, .fmt = t.fmt, .w = t.w, .h = t.h}, name);
        for (uint32_t face = 0; t.cube && face < 6; face++) {  // +x -x +y -y +z -z
            auto image = CapFace(t, face);
            st = D3D12_RESOURCE_STATE_COPY_DEST;
            if (image) CapSave({.res = image.Get(), .state = &st, .fmt = t.fmt, .w = t.w, .h = t.h},
                               (std::string(name) + "_face" + char('0' + face)).c_str());
        }
        fprintf(cap_, "tex %08X %s\n", t.data, t.guest.c_str());
        if (t.zero) {
            zeros++;
            zero += ' ';
            zero += name + 4;  // the address
        }
    }
    LOGI("d3d12: capture: %zu of %zu dumped textures are all zero in guest memory%s", zeros, cap_tex_.size(),
         zero.c_str());
    FinishProbe(f);
    cap_values_.Finish(cap_);
    fclose(cap_);
    cap_ = nullptr;
    cap_tex_.clear();
    LOGI("d3d12: frame captured to %s", cap_dir_.string().c_str());
    notice_stamp_ = cap_stamp_;
    notice_until_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    // the window confirms it to whoever pressed Insert: a beep, and the folder's name in its title
    if (auto* window = static_cast<HWND>(host_.WindowHandle()))
        PostMessageW(window, diag::kCaptureSavedMessage, WPARAM(cap_stamp_), 0);
}

void D3D12Backend::StartCapture() {
    SYSTEMTIME tm;
    GetLocalTime(&tm);
    char stamp[32];
    snprintf(stamp, sizeof(stamp), "%02u%02u%02u", tm.wHour, tm.wMinute, tm.wSecond);
    cap_stamp_ = uint32_t(tm.wHour) * 10000 + uint32_t(tm.wMinute) * 100 + tm.wSecond;
    std::error_code ec;
    cap_dir_ = std::filesystem::weakly_canonical(host_.CaptureDirectoryBase() / diag::CaptureDir() / stamp, ec);
    std::filesystem::create_directories(cap_dir_, ec);
    cap_ = _wfopen((cap_dir_ / "frame.txt").c_str(), L"w");
    if(!cap_)throw std::runtime_error("Native frame capture text open failed");
    cap_values_.Start(cap_dir_);
    cap_i_ = cap_rt_ = 0;
    cap_seen_.clear();
    cap_sh_.clear();
    probes_.clear();
    probe_rb_.Reset();
    probe_q_.Reset();
    float fx = 0;
    float fy = 0;
    probe_on_ = diag::CaptureProbe(fx, fy);
    probe_pointer_ = false;
    if (float px, py; !probe_on_ && diag::CapturePointer(px, py)) {
        // the pointer over the window, onto the picture the frame viewport shows there
        const D3D12_VIEWPORT vp = FrameViewport();
        if (vp.Width > 0 && vp.Height > 0) {
            fx = (px * float(display_.Width()) - vp.TopLeftX) / vp.Width;
            fy = (py * float(display_.Height()) - vp.TopLeftY) / vp.Height;
            probe_on_ = probe_pointer_ = fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1;
        }
    }
    probe_fx_ = fx;
    probe_fy_ = fy;
    if (!probe_on_) return;
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_READBACK};
    D3D12_RESOURCE_DESC bd = BufferDesc(uint64_t(kProbeSlots) * (kProbeSlotBytes + sizeof(uint64_t)));
    D3D12_QUERY_HEAP_DESC qd{D3D12_QUERY_HEAP_TYPE_OCCLUSION, kProbeSlots, 0};
    if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                             IID_PPV_ARGS(&probe_rb_))) ||
        FAILED(dev_->CreateQueryHeap(&qd, IID_PPV_ARGS(&probe_q_)))) {
        probe_rb_.Reset();
        probe_q_.Reset();
        LOGE("d3d12: capture probe buffers not made, the capture probes nothing");
        return;
    }
    LOGI("d3d12: capture probe at %.3f,%.3f of the picture", fx, fy);
}

// the probed pixel of a frame sized colour target into the next slot, under the number frame.txt just gave the clear or
// draw; recorded after it, so the GPU copies what it left
bool D3D12Backend::ProbeTarget(Target& t, bool clear) {
    float fx;
    float fy;
    if (!probe_rb_ || t.depth || !IsFrameTarget(t) || t.fmt != kBgra || probes_.size() >= kProbeSlots ||
        !ProbePoint(fx, fy)) {
        return false;
    }
    // the point is on the picture as presented, which may be some of the frame's rows (BlitFrame)
    float fv = fy;
    if (host_bindings_.picture_height && guest_h_) {
        fv = (float(host_bindings_.picture_top) + fy * float(host_bindings_.picture_height)) / float(guest_h_);
    }
    probe_x_ = std::min(uint32_t(fx * float(t.w)), t.w - 1);
    probe_y_ = std::min(uint32_t(fv * float(t.h)), t.h - 1);
    uint32_t slot = uint32_t(probes_.size());
    D3D12_TEXTURE_COPY_LOCATION dst{probe_rb_.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    dst.PlacedFootprint.Offset = uint64_t(slot) * kProbeSlotBytes;
    dst.PlacedFootprint.Footprint = {kBgra, 1, 1, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT};
    D3D12_TEXTURE_COPY_LOCATION src{t.res.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_BOX box{probe_x_, probe_y_, 0, probe_x_ + 1, probe_y_ + 1, 1};
    D3D12_RESOURCE_STATES was = t.state;
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    List()->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    Transition(t.res.Get(), t.state, was);
    probes_.push_back({cap_i_ - 1, t.data, clear});
    // every slot is resolved, so every slot's query is ended: a clear's is empty
    if (clear) {
        List()->BeginQuery(probe_q_.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, slot);
        List()->EndQuery(probe_q_.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, slot);
    }
    return true;
}

// the draw again over the probed pixel alone, writing nothing and testing neither depth nor stencil: whether its
// triangles reach that pixel at all, what its pixel shader discards (alpha test, alpha kill) left out
void D3D12Backend::ProbeCover(const PsoKey& k, const DrawShaders& sh, const Assembled& a, ID3D12PipelineState* pso,
                              const temp_recomp::ScissorCoverage& scissor) {
    uint32_t slot = uint32_t(probes_.size() - 1);
    PsoKey cover = k;
    cover.blend = cover.src = cover.dst = cover.op = 0;
    cover.wmask = 0;
    cover.zen = cover.zwrite = cover.zfunc = 0;
    cover.sten = cover.sfunc = cover.smask = cover.swmask = cover.sfail = cover.szfail = cover.spass = 0;
    cover.zbias = 0;
    cover.zslope = 0;
    D3D12_RECT px{LONG(probe_x_), LONG(probe_y_), LONG(probe_x_) + 1, LONG(probe_y_) + 1};
    bool inside=scissor.Contains(int32_t(probe_x_),int32_t(probe_y_));
    ID3D12PipelineState* reach = inside ? EnsurePipeline(cover, sh.vs_code, sh.ps_code) : nullptr;
    List()->BeginQuery(probe_q_.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, slot);
    if (reach) {
        draw_bindings_.Pipeline(cl_.Get(), reach);
        draw_bindings_.Scissors(cl_.Get(), 1, &px);
        DrawGeometry(a);
        D3D12_RECT restore{};if(scissor.count){const auto&r=scissor.regions[0];restore={r.left,r.top,r.right,r.bottom};}draw_bindings_.Scissors(cl_.Get(), 1,&restore);
        draw_bindings_.Pipeline(cl_.Get(), pso);
    }
    List()->EndQuery(probe_q_.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, slot);
}

// frame.txt ends with every clear and draw that changed the probed pixel or reached it, per target. The log names the
// presented frame's last change, the draw whose colour the picture shows there (a clear when no draw coloured it), and
// the draws that reached the pixel after it and left it as it was: behind it, or drawing nothing that shows
void D3D12Backend::FinishProbe(const Target* front) {
    float fx;
    float fy;
    if (!probe_rb_ || !ProbePoint(fx, fy)) return;
    ComPtr<ID3D12Resource> rb = std::move(probe_rb_);
    ComPtr<ID3D12QueryHeap> q = std::move(probe_q_);
    const uint64_t reach_at = uint64_t(kProbeSlots) * kProbeSlotBytes;  // where the coverage results start
    fprintf(cap_,
            "\nprobe %.3f,%.3f of the picture%s, pixel %u,%u: each clear or draw that changed it (B G R A after it) or whose "
            "triangles reach it, depth and stencil untested\n",
            fx, fy, probe_pointer_ ? " (mouse pointer at Insert)" : "", probe_x_, probe_y_);
    if (probes_.empty()) {
        fprintf(cap_, "nothing drew into a frame sized target\n");
        LOGI("d3d12: capture probe %.3f,%.3f: nothing drew into a frame sized target", fx, fy);
        return;
    }
    List()->ResolveQueryData(q.Get(), D3D12_QUERY_TYPE_BINARY_OCCLUSION, 0, UINT(probes_.size()), rb.Get(), reach_at);
    Submit(true, GpuWaitReason::Capture);
    uint8_t* p = nullptr;
    D3D12_RANGE read{0, SIZE_T(reach_at + probes_.size() * sizeof(uint64_t))};
    if (FAILED(rb->Map(0, &read, reinterpret_cast<void**>(&p)))) {
        LOGE("d3d12: capture probe results not read");
        return;
    }
    constexpr uint32_t kListed = 16;  // draws the log names after the last change, frame.txt has them all
    std::unordered_map<uint32_t, uint32_t> value;  // each target's pixel as last read
    const Probe* last = nullptr;                    // the presented frame's last change
    uint32_t last_value = 0;
    uint32_t changes = 0;
    uint32_t reached = 0;
    uint32_t after = 0;
    std::string listed;
    for (size_t i = 0; i < probes_.size(); i++) {
        const Probe& pr = probes_[i];
        uint32_t v;
        uint64_t hit;
        std::memcpy(&v, p + i * kProbeSlotBytes, sizeof(v));
        std::memcpy(&hit, p + reach_at + i * sizeof(uint64_t), sizeof(hit));
        auto [it, first] = value.try_emplace(pr.rt, v);
        bool changed = first || it->second != v;
        it->second = v;
        if (!changed && !hit) continue;
        fprintf(cap_, "%04u %-5s rt %08X %02X %02X %02X %02X%s%s\n", pr.index, pr.clear ? "clear" : "draw", pr.rt,
                v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, v >> 24, changed ? " changed" : "", hit ? " reaches" : "");
        if (!front || pr.rt != front->data) continue;
        if (hit) reached++;
        if (changed) {
            last = &pr;
            last_value = v;
            changes++;
            after = 0;
            listed.clear();
        } else if (after++ < kListed) {
            char n[8];
            snprintf(n, sizeof(n), " %04u", pr.index);
            listed += n;
        }
    }
    D3D12_RANGE none{0, 0};
    rb->Unmap(0, &none);
    if (!last) {
        LOGI("d3d12: capture probe %.3f,%.3f: the presented frame was not probed, frame.txt lists the targets that were",
             fx, fy);
        return;
    }
    if (after > kListed) listed += " ...";
    LOGI("d3d12: capture probe %.3f,%.3f (pixel %u,%u of %08X): %u changes, the last by %s %04u to B G R A %02X %02X %02X "
         "%02X; %u draws reach it, %u of them after that change left it as it was:%s",
         fx, fy, probe_x_, probe_y_, last->rt, changes, last->clear ? "clear" : "draw", last->index, last_value & 0xFF,
         (last_value >> 8) & 0xFF, (last_value >> 16) & 0xFF, last_value >> 24, reached, after,
         listed.empty() ? " none" : listed.c_str());
}

void D3D12Backend::PrepareGammaRamp() {
    const auto status = gamma_ramp_.Prepare(*dev_.Get(),
        [this](uint32_t bytes, uint32_t alignment) { return Upload(bytes, alignment); },
        [this](ID3D12Resource* texture, D3D12_RESOURCE_STATES& state, D3D12_RESOURCE_STATES next) {
            Transition(texture, state, next);
        },
        [this] { return List(); });
    if (!CheckD3D12Init(status, "gamma lookup texture creation"))
        throw std::runtime_error("could not create the pending gamma lookup texture");
}

D3D12_VIEWPORT D3D12Backend::FrameViewport() const {
    // the frame is already drawn at the shape it is shown at: 16:9 widened to the output, or 4:3
    float aspect = host_.TargetAspect();
    float w = float(display_.Width());
    float h = float(display_.Height());
    float vw = std::min(w, h * aspect);
    float vh = vw / aspect;
    return {(w - vw) / 2, (h - vh) / 2, vw, vh, 0, 1};
}

void D3D12Backend::BlitFrame(Target& t, const D3D12_VIEWPORT& vp) {
    // only the rows the title draws into: uv is origin and size, so a game that renders a shorter
    // picture inside the console frame has its dead rows left behind instead of shown as bars
    float v0 = 0.0f, dv = 1.0f;
    if (host_bindings_.picture_height && guest_h_) {
        v0 = float(host_bindings_.picture_top) / float(guest_h_);
        dv = float(host_bindings_.picture_height) / float(guest_h_);
    }
    float uv[4] = {0, v0, 1, dv};
    D3D12_RECT scissor{0, 0, LONG(display_.Width()), LONG(display_.Height())};
    draw_bindings_.Viewports(cl_.Get(), 1, &vp);
    draw_bindings_.Scissors(cl_.Get(), 1, &scissor);
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    // One linear tap averages two by two of the frame's pixels; a frame shrunk further needs more
    const float ratio = std::max(float(t.w) / vp.Width, float(t.h) * dv / vp.Height);
    const uint32_t taps = uint32_t(std::ceil(std::max(ratio * 0.5f, 1.0f) - kTapsSlack));
    Blit(t.res.Get(), t.fmt, uv, {.gamma = gamma_ramp_.Enabled(), .taps = taps});
}

bool D3D12Backend::DrawUnscaledFrame(Target& t, const D3D12_VIEWPORT& viewport,
                                    D3D12_CPU_DESCRIPTOR_HANDLE output) {
    if (!unscaled_present_supported_ || !t.res || t.depth || t.fmt != kBgra || display_.Hdr() || gamma_ramp_.Enabled() ||
        host_bindings_.picture_height ||
        !temp_recomp::CanDrawUnscaledPresent(t.res->GetDesc(), viewport, display_.Width(), display_.Height(), t.range)) return false;
    auto* pipeline = EnsureFullscreenPipeline(temp_recomp::D3D12FullscreenPass::BlitUnscaled, kBgra);
    if (!pipeline) return false;
    const uint32_t slot = AllocSrvSlots(1);
    temp_recomp::WriteD3D12FullscreenTexture(*dev_.Get(), t.res.Get(), kBgra, srv_addresses_.Cpu(slot));
    Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    temp_recomp::RecordUnscaledPresent(*List(), draw_bindings_, *pipeline, srv_addresses_.Gpu(slot), output,
                                      viewport, display_.Width(), display_.Height());
    if (measure_frame_owners_) ++unscaled_draws_;
    bound_rt_ = bound_ds_ = nullptr;
    return true;
}

bool D3D12Backend::DrawLinearFrame(Target& target, D3D12_CPU_DESCRIPTOR_HANDLE output) {
#if __has_include("linear-present-vs.generated.h") && __has_include("linear-present-ps.generated.h")
#if TEMP_RECOMP_BUILD_DXC_SHADERS
    if (!dxc_path_.empty()) return false;
#endif
    if (!target.res || target.depth || target.fmt != kBgra || display_.Hdr() || gamma_ramp_.Enabled() ||
        host_bindings_.picture_height || !temp_recomp::CanDrawLinearPresent(target.res->GetDesc(), target.range) ||
        target.w > display_.Width() * 2 || target.h > display_.Height() * 2)  // more than one tap a pixel: BlitFrame
        return false;
    auto* pipeline = EnsureFullscreenPipeline(temp_recomp::D3D12FullscreenPass::BlitLinear, kBgra);
    if (!pipeline) return false;

    const uint32_t slot = AllocSrvSlots(1);
    const uint32_t samplers = EnsureBlitSamplers();
    temp_recomp::WriteD3D12FullscreenTexture(*dev_.Get(), target.res.Get(), kBgra, srv_addresses_.Cpu(slot));
    Transition(target.res.Get(), target.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    SetBlitTarget(output, display_.Width(), display_.Height());
    temp_recomp::RecordD3D12LinearPresent(*List(), draw_bindings_, *pipeline,
        {srv_addresses_.Gpu(slot), sampler_pages_.Gpu(samplers)});
    if (measure_frame_owners_) ++linear_present_draws_;
    return true;
#else
    return false;
#endif
}

void D3D12Backend::RenderUi() {
    // A game without a host UI has no ImGui frame to produce. Avoid lazy
    // font texture/shader creation on its first present and empty work later.
    // Titles with a UI callback keep the complete existing path; capture runs
    // add their notices while one shows.
    pause_shown_ = false;
    const bool notice = capture_notices_ && PrepareCaptureNotice();
    if (!host_bindings_.draw_overlay && !notice) return;
    TEMP_XBE_ZONE("Native host UI frame");
    std::lock_guard lock(host_bindings_.overlay_lock);
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (host_bindings_.draw_overlay) host_bindings_.draw_overlay(fps_);
    if (notice)
        temp_recomp::PauseOverlay().Show(temp_recomp::TitlePauseMenu().Read(), pause_shown_,
                                         notice_until_ > std::chrono::steady_clock::now() ? std::optional(notice_stamp_) : std::nullopt,
                                         start_notice_opacity_);
    ImGui::Render();
    ID3D12DescriptorHeap* uh[] = {ui_heap_.Get()};
    draw_bindings_.InvalidateTables(); OrderedList()->SetDescriptorHeaps(1, uh);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), OrderedList());
    draw_bindings_.Reset(!ext_);
}

// Whether this picture has PAUSED, a saved frame's name or the start hint on it
bool D3D12Backend::PrepareCaptureNotice() {
    const auto now = std::chrono::steady_clock::now();
    pause_shown_ = temp_recomp::FramePause::Paused();
    if (!start_notice_from_) {
        start_notice_from_ = now;
        start_notice_until_ = now + std::chrono::seconds(temp_recomp::TitlePauseMenu().Read().announce);
    }
    if (pause_shown_) start_notice_until_ = now;  // whoever paused knows how
    const auto seconds = [](auto time) { return std::chrono::duration<float>(time).count(); };
    start_notice_opacity_ = temp_recomp::PauseMenu::AnnounceOpacity(seconds(now - *start_notice_from_),
                                                                    seconds(start_notice_until_ - now));
    return pause_shown_ || notice_until_ > now || start_notice_opacity_ > 0;
}

// Paused: the frame stays up and the title waits. The controllers are read here, and the same frame is shown again
// with the overlay when that changed, in a fresh frame slot each time as RotateCompletionStorage takes one.
void D3D12Backend::HoldPaused(Target* t) {
    using Clock = std::chrono::steady_clock;
    auto& menu = temp_recomp::TitlePauseMenu();
    uint32_t drawn = menu.Revision();
    bool notice = notice_until_ > Clock::now();
    auto last = Clock::now();
    while (!temp_recomp::ShutdownRequested() && temp_recomp::FramePause::HeldAfter(std::chrono::milliseconds(16))) {
        const auto now = Clock::now();
        if (host_bindings_.poll_paused) host_bindings_.poll_paused(std::chrono::duration<float>(now - last).count());
        last = now;
        const uint32_t revision = menu.Revision();
        if (!capture_notices_ || (revision == drawn && notice == (notice_until_ > now))) continue;
        drawn = revision;
        notice = notice_until_ > now;
        storage_frame_ = (storage_frame_ + 1) % kFrames;
        ResetFrame();
        DrawFrame(t, display_.CurrentBufferIndex());
        Submit(false);
        if (FAILED(display_.Present(true))) throw std::runtime_error("Native DXGI presentation failed");
    }
}

void D3D12Backend::DrawFrame(Target* t, uint32_t bi) {
    auto* buffer = display_.Buffer(bi);
    if (!buffer) throw std::runtime_error("Invalid DXGI back-buffer index");
    D3D12_RESOURCE_STATES bs = D3D12_RESOURCE_STATE_PRESENT;
    Transition(buffer, bs, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE rh = target_views_.Display(bi);
    if (display_.Hdr()) {
        // Compose the game and overlay together before mapping to HDR.
        const auto view = hdr_composite_.BeginSdr([this](auto* resource, auto& state, auto next) {
            Transition(resource, state, next);
        });
        Compose(t, view);
        DrawHdr(rh);
    } else {
        Compose(t, rh);
    }
    Transition(buffer, bs, D3D12_RESOURCE_STATE_PRESENT);
}

// the picture the SDR swap chain shows, into rh: cleared black, the frame, the overlay and the HUD over it
void D3D12Backend::Compose(Target* t, D3D12_CPU_DESCRIPTOR_HANDLE rh) {
    const auto viewport = t ? FrameViewport() : D3D12_VIEWPORT{};
    const bool full = t && !ext_ && !g_shader_hooks && !cap_ && !native_recording_ && !draw_history_.Enabled() &&
        temp_recomp::IsFullPresentationViewport(viewport, display_.Width(), display_.Height());
    if (full && (DrawUnscaledFrame(*t, viewport, rh) || DrawLinearFrame(*t, rh))) {
        RenderUi();
        return;
    }
    // The opaque blit fills every pixel when its standard pipeline is ready.
    const bool covers_target = full && fullscreen_pipelines_.Find(temp_recomp::D3D12FullscreenPass::Blit, kBgra);
    if (!covers_target) {
        const float black[4] = {0, 0, 0, 1};
        List()->ClearRenderTargetView(rh, black, 0, nullptr);
    }
    OrderedList()->OMSetRenderTargets(1, &rh, FALSE, nullptr);
    bound_rt_ = bound_ds_ = nullptr;
    if (t) BlitFrame(*t, viewport);
    RenderUi();
}

// HDR output: map the SDR composite into the back buffer through the HDR mapping shader, with the settings as they are this present, so the panel's
// paper white and peak show at once
void D3D12Backend::DrawHdr(D3D12_CPU_DESCRIPTOR_HANDLE rh) {
    uint32_t white = 0;
    uint32_t setting = 0;
    if (!display_.HdrOnSdr()) {
        const auto levels = host_.HdrLevels();
        white = levels.paper_white;
        setting = levels.peak;
        if (white != map_white_ || setting != map_peak_) {
            map_white_ = white;
            map_peak_ = setting;
            char text[160];
            MappingText(text, sizeof(text));
            LOGR("d3d12: HDR %s", text);
        }
    }
    const auto& k = hdr_mapping_.Constants(display_.HdrOnSdr(), white, setting, display_.Output().Description().MaxLuminance);
    Begin();  // RenderUi left ImGui's descriptor heap and root signature bound
    hdr_composite_.BeginMapping([this](auto* resource, auto& state, auto next) {
        Transition(resource, state, next);
    });
    auto* pipeline = EnsureFullscreenPipeline(temp_recomp::D3D12FullscreenPass::Hdr, kHdrFormat);
    if (!pipeline) return;

    const uint32_t slot = AllocSrvSlots(temp_recomp::D3D12HdrComposite::SourceCount);
    hdr_composite_.WriteSources(*dev_.Get(), [this, slot](unsigned index) {
        return srv_addresses_.Cpu(slot + index);
    });

    const Alloc constants = Upload(256, 256);
    std::memcpy(constants.cpu, k.data(), sizeof(k));
    OrderedList()->OMSetRenderTargets(1, &rh, FALSE, nullptr);
    SetFullViewport(display_.Width(), display_.Height());
    DrawFullScreen(pipeline, constants.gpu, slot);
    bound_rt_ = bound_ds_ = nullptr;
}

void D3D12Backend::RetireReclaimedTargetMirrors() {
    if (!SupportsHostSurfaceTargets() ||
        cap_ || g_shader_hooks || native_recording_ || draw_history_.Enabled()) return;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (temp_recomp::ObservingConsumerInput()) return;
#endif
    // Submit will seal these references on the list that could still read
    // the target. A logically released but still owned mirror remains valid.
    const bool swept = target_reclamation_.AfterPresent(presents_, targets_, TargetBackingReclaimed,
        [this](auto target) { ReleaseTarget(target); });
    if (!swept || late_.empty()) return;

    std::unique_lock lock(late_lock_, std::try_to_lock);
    if (!lock) return;
    // Cold trim owns the readback slots. Keep any outstanding snapshot
    // deadline, even after the target's guest backing has been reclaimed.
    const auto empty_reclaimed = [](const Late& readback) {
        return readback.mirror_lifetime && readback.mirror_lifetime->Reclaimed() &&
            !readback.snapshot_release_at &&
            std::ranges::none_of(readback.rb, [](const auto& slot) { return bool(slot); });
    };
    const auto cached_projection = [](const Late& readback) -> ID3D12Resource* {
        return readback.down_state == D3D12_RESOURCE_STATE_COPY_SOURCE ? readback.down.Get() : nullptr;
    };
    bool projected_history = false;
    std::erase_if(late_, [&](const auto& entry) {
        const auto& readback = entry.second;
        if (!empty_reclaimed(readback)) return false;
        if (!readback.down) return true;
        projected_history |= cached_projection(readback) != nullptr;
        return false;
    });
    if (!projected_history || late_.size() < 2) return;

    // The normal path shares a projection only for the same guest dimensions.
    // Retain each distinct allocation, preferring records still needed to read.
    // If the projection has no other owner, its first reclaimed record stays.
    try {
        std::unordered_map<ID3D12Resource*, const Late*> cached;
        for (const auto& entry : late_) {
            const auto& readback = entry.second;
            if (auto* projection = cached_projection(readback); projection && !empty_reclaimed(readback))
                cached.try_emplace(projection, &readback);
        }
        std::erase_if(late_, [&](const auto& entry) {
            const auto& readback = entry.second;
            auto* projection = cached_projection(readback);
            if (!projection || !empty_reclaimed(readback)) return false;
            return cached.try_emplace(projection, &readback).first->second != &readback;
        });
    } catch (const std::bad_alloc&) {
        // Optional history cleanup can retry on the next reclamation sweep.
    }
}

void D3D12Backend::SweepReclaimedTextureCohorts(uint64_t presented) {
    constexpr uint64_t sweep = 60, idle = 600;
    if (presented % sweep || ext_ || g_shader_hooks || cap_ || native_recording_ ||
        draw_history_.Enabled() || srv_history_) return;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (temp_recomp::ObservingConsumerInput()) return;
#endif
    reclaimed_textures_.Expire(fence_->GetCompletedValue(), presented);

    using Shape = temp_recomp::D3D12ReusableTextureShape;
    struct Candidate { decltype(textures_)::iterator texture; Shape shape; };
    std::array<Candidate, 32> inline_candidates{};
    std::vector<Candidate> overflow;
    size_t count = 0;
    try {
        for (auto at = textures_.begin(); at != textures_.end(); ++at) {
            const auto& texture = at->second;
            const auto used = texture.UsageFrame();
            if (!texture.res || !texture.native || texture.image_resource || texture.upload_failed ||
                texture.reused_sampled_state || !texture.guest_backing.Reclaimed() || !used ||
                used > presented || presented - used > idle) continue;
            const auto shape = Shape::Describe(texture.res->GetDesc());
            if (!shape) continue;
            if (count < inline_candidates.size()) {
                inline_candidates[count++] = {at, shape};
            } else {
                if (overflow.empty()) overflow.assign(inline_candidates.begin(), inline_candidates.end());
                overflow.push_back({at, shape});
            }
        }
    } catch (const std::bad_alloc&) {
        // An optional sweep can run again after memory pressure subsides.
        return;
    }

    const bool grouped = !overflow.empty();
    auto* retirement = &CurrentFrame().garbage;
    if (grouped) {
        retirement = reclaimed_textures_.BeginDuplicateRetirement();
        if (!retirement) return;
        // Keep small sweeps allocation-free and in their usual order. Sort
        // larger sweeps once so finding each cohort never requires rescanning
        // all of the candidates for each distinct texture shape.
        const auto key = [](const Shape& s) { return std::tuple{s.width, s.height, s.format, s.levels}; };
        std::sort(overflow.begin(), overflow.end(), [&](const Candidate& a, const Candidate& b) {
            return key(a.shape) < key(b.shape);
        });
    }
    const auto candidates = grouped ? std::span(overflow) : std::span(inline_candidates).first(count);
    for (size_t next = 0; next < candidates.size();) {
        const auto first = next++;
        const auto shape = candidates[first].shape;
        if (grouped)
            while (next < candidates.size() && candidates[next].shape == shape) ++next;
        const auto limit = grouped ? next : candidates.size();
        if (!shape || reclaimed_textures_.Contains(shape)) continue;
        size_t representative = first, members = 1;
        for (size_t at = first + 1; at < limit; ++at) {
            if (candidates[at].shape != shape) continue;
            ++members;
            if (candidates[at].texture->second.UsageFrame() > candidates[representative].texture->second.UsageFrame())
                representative = at;
        }
        if (members < 2) continue;
        auto& garbage = *retirement;
        try {
            garbage.reserve(garbage.size() + members - 1);
        } catch (const std::bad_alloc&) {
            return;
        }
        auto& donor = candidates[representative].texture->second;
        // Keep the allocation until the last member's original age-out sweep.
        const auto keep_through = (donor.UsageFrame() + idle) / sweep * sweep + sweep - 1;
        if (!reclaimed_textures_.Store(shape, donor.res, keep_through)) break;
        for (size_t at = first; at < limit; ++at) {
            auto& candidate = candidates[at];
            if (candidate.shape != shape) continue;
            if (at != representative) garbage.push_back(std::move(candidate.texture->second.res));
            textures_.erase(candidate.texture);
            candidate.shape = {};
        }
    }
}

void D3D12Backend::ReleaseOldTextures() {
    constexpr uint64_t kSweepEvery = 60;    // presents between sweeps
    constexpr size_t kTexturesKept = 2048;  // no sweep below this many
    constexpr uint64_t kIdleFrames = 600;
    // Native image versions can outlive a level in a small cache too. Keep
    // the existing idle delay and frame-owned GPU retirement for eligible ones.
    static const bool native_idle=[] {
        const char*value=std::getenv("TEMP_RECOMP_NATIVE_IDLE_IMAGE_RECLAIM");
        if(!value||!std::strcmp(value,"0"))return false;
        if(!std::strcmp(value,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_NATIVE_IDLE_IMAGE_RECLAIM must be0or1");
    }();
    const bool sweep_all=textures_.size()>kTexturesKept;
    const bool inspect_backing = !ext_ && !g_shader_hooks && !cap_ &&
        !native_recording_ && !draw_history_.Enabled();
    if (presents_ % kSweepEvery != 0 || (!sweep_all && !native_idle && !inspect_backing)) return;
    // Keep a recent native working set warm even when a paused UI is the
    // only thing being drawn. Preserve the complete last-use frame at the
    // boundary, so a scene larger than the floor is not split arbitrarily.
    constexpr size_t kNativeWarmImages = 128;
    uint64_t native_cold_before = 0;
    if (native_idle) {
        std::vector<uint64_t> used;
        used.reserve(textures_.size());
        for (const auto& entry : textures_)
            if (entry.second.native) used.push_back(entry.second.UsageFrame());
        if (used.size() > kNativeWarmImages) {
            auto boundary = used.begin() + kNativeWarmImages - 1;
            std::nth_element(used.begin(), boundary, used.end(),
                             [](uint64_t a, uint64_t b) { return a > b; });
            native_cold_before = *boundary;
        }
    }
    for (auto it = textures_.begin(); it != textures_.end();) {
        const auto last_use = it->second.UsageFrame();
        const bool reclaim = native_idle && it->second.native
            ? last_use < native_cold_before : sweep_all;
        const auto* inline_backing = inspect_backing ? it->second.inline_backing.get() : nullptr;
        const bool retire = temp_recomp::RetireTextureCacheEntry(
            presents_, last_use, kIdleFrames, kSweepEvery, reclaim, inline_backing);
        const bool idle = last_use < presents_ && presents_ - last_use > kIdleFrames;
        if (retire || (idle && inspect_backing && !it->second.image_resource &&
                       it->second.guest_backing.Released([this](uint32_t base) { return guest_memory_.AllocationSize(base); }))) {
            if (it->second.res) CurrentFrame().garbage.push_back(it->second.res);
            it = textures_.erase(it);
        } else {
            ++it;
        }
    }
}

// Every caller has retired the actual frame fence,discarded CPU slices and
// reset its command list. Reuse the original transactional grow implementation.
void D3D12Backend::GrowCompletedUploadFrame(Frame& f) {
    if (SharedUpload(f)) return;
    if (shared_draining_ && !f.upload && f.grow_to > f.capacity) {
        CreateMissingUploadOwner(f);
        return;
    }
    if (demand_uploads_ && !f.used && f.grow_to == f.capacity &&
        f.capacity == temp_recomp::D3D12UploadPages::PreferredPageBytes &&
        f.upload_pages.PromoteCompletedPage(fence_.Get(), f.fence, true,
                                            f.upload, f.map, f.upload_gpu, f.capacity)) {
        f.grow_to = f.capacity;
    }
    if (f.grow_to > f.capacity) {
        const uint64_t old_capacity = f.capacity;
        // All slices are discarded and the real fence completed. Release
        // additional scratch before the original larger contiguous fallback,
        // avoiding an extra retained-page peak. The original primary remains
        // usable if that native replacement fails.
        if(!f.upload_pages.Release(fence_->GetCompletedValue(),f.fence,true))throw std::runtime_error("Native upload page fallback retirement rejected");
        texture_upload_tail_.ReleaseScratch(storage_frame_);
        HRESULT hr = temp_recomp::GrowD3D12UploadArena(dev_.Get(), fence_.Get(), f.fence,
            true, f.upload, f.map, f.capacity, f.used, f.grow_to);
        if (SUCCEEDED(hr)) {
            f.upload_gpu = f.upload->GetGPUVirtualAddress();
            if (diag::Perf()) LOGR("native upload arena grew: cpu %p bytes %llu (was %llu)",
                static_cast<void*>(f.map), static_cast<unsigned long long>(f.capacity),
                static_cast<unsigned long long>(old_capacity));
        } else if (upload_growth_failures_++ < 4) {
            LOGR("native upload arena growth skipped: %08lX; existing arena/spill fallback retained",
                static_cast<unsigned long>(hr));
        }
        f.grow_to = f.capacity;
    }
}

bool D3D12Backend::CanReuseUploadOwner() const noexcept {
    bool reuse = reuse_completed_uploads_ && !ext_ && !g_shader_hooks && !cap_ && !native_recording_;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    reuse = reuse && !temp_recomp::ObservingConsumerInput();
#endif
    return reuse;
}

void D3D12Backend::ReuseUploadOwner(Frame& f, uint64_t completed) {
    if(completed==UINT64_MAX)throw std::runtime_error("native device removed during upload ownership reuse");
    const auto previous=f.capacity;
    if(temp_recomp::ReuseCompletedUploadOwner(f,frames_,completed,true,kRegularUploadOwners)){
        ++upload_owner_handoffs_;upload_owner_retired_bytes_+=previous;
    }
}

void D3D12Backend::CreateMissingUploadOwner(Frame& f, uint64_t first_upload) {
    uint64_t largest = upload_budget_.initial;
    uint64_t second = largest;
    uint64_t recent_use = 0;
    bool spilled = false;
    for (const auto& frame : frames_) {
        if (!frame.upload) continue;
        if (frame.capacity >= largest) {
            second = largest;
            largest = frame.capacity;
        } else {
            second = std::max(second, frame.capacity);
        }
        recent_use = std::max(recent_use, frame.used + frame.upload_pages.Used());
        spilled |= frame.upload_spilled || frame.grow_to > frame.capacity;
    }
    const bool adaptive_first_use = first_upload && demand_uploads_ &&
        CanReuseUploadOwner() && !UsesSourceStateTables() && !draw_history_.Enabled() && !srv_history_;
    const bool replace_shared = shared_draining_ && f.capacity;
    const auto requested = replace_shared ? std::max(f.capacity, f.grow_to)
        : adaptive_first_use ? temp_recomp::FirstUseUploadArenaCapacity(
            upload_budget_, largest, second, first_upload, recent_use, spilled) : largest;
    ComPtr<ID3D12Resource>resource;uint8_t*mapped=nullptr;
    const auto hr=temp_recomp::CreateD3D12UploadBuffer(dev_.Get(),requested,resource,mapped);
    if(FAILED(hr))throw std::runtime_error("native upload ownership fallback allocation failed");
    if (replace_shared && requested > f.capacity) {
        if (!f.upload_pages.Release(fence_->GetCompletedValue(), f.fence, true))
            throw std::runtime_error("native upload growth page retirement refused");
        texture_upload_tail_.ReleaseScratch(storage_frame_);
    }
    f.upload=std::move(resource);f.map=mapped;f.capacity=f.grow_to=requested;
    f.upload_gpu=f.upload->GetGPUVirtualAddress();++upload_owner_recreations_;
    quiet_upload_spare_.Delayed(presents_);
    if (replace_shared)
        LOGR("shared upload dedicated fallback: present %llu slot %u bytes %llu",
             (unsigned long long)presents_, storage_frame_, (unsigned long long)requested);
}

void D3D12Backend::ResetFrame() {
    FlushStripBatch();
    Frame& f = CurrentFrame();
    uint64_t reset_completion = 0;
    auto reset = cl_.ResetCompletedAllocator(storage_frame_, reset_completion);
    if (reset == DXGI_ERROR_WAS_STILL_DRAWING) {
        auto perf_wait = PerfStart();
        WaitFence(cl_.Submitted(storage_frame_), GpuWaitReason::FrameReuse);
        PerfAdd(g_perf.wait, perf_wait);
        reset = cl_.ResetCompletedAllocator(storage_frame_, reset_completion);
    }
    if (!CheckD3D12Init(reset, "frame allocator reset"))
        throw std::runtime_error("native frame allocator reset failed");
    completion_epoch_=0;
    if(image_resource_retention_epoch_==UINT64_MAX)throw std::overflow_error("Native image retention identity exhausted");
    if (!CheckD3D12Init(texture_residency_.CollectCompleted(), "sampled texture residency completion"))
        throw std::runtime_error("native sampled texture residency completion failed");
    if (!f.ReleaseCompletedReferences(reset_completion))
        throw std::runtime_error("Native frame ownership release rejected");
    ++image_resource_retention_epoch_;
    draw_constant_upload_.Clear();
    queued_vertex_upload_.Clear();
    const auto completed = fence_.RefreshCompletedValue(reset_completion);
    encoded_completion_ = completed;
    if (!ResetCompletedUploads(reset_completion))
        throw std::runtime_error("Native frame upload page reset rejected");
    ResetSharedUpload(f, completed);
    texture_upload_tail_.Collect(completed);
    // The active slot may receive CPU-only releases after a submission. Only
    // inactive slots with an unchanged ownership list sealed by a real GPU
    // submission are eligible, and all fences remain on the normal path.
    if (!ext_ && !UsesSourceStateTables()) {
        size_t ready = 0;
        for (auto& retired : frames_) {
            if (&retired == &f) continue;
            const auto slices_before = measure_frame_owners_ ? retired.array_slices.size() : 0;
            ready += retired.RetireInactiveReferences(completed, true, measure_frame_owners_);
            if (measure_frame_owners_)
                retired_frame_slice_references_ += slices_before - retired.array_slices.size();
        }
        if (ready) {
            ++ready_frame_owner_boundaries_;
            ready_frame_owner_references_ += ready;
            most_frame_owner_references_ = std::max(most_frame_owner_references_,ready);
        }
    }
    if (FAILED(f.ResetCompletedDescriptors(reset_completion, storage_frame_, *dev_.Get(),
                                          adaptive_srv_frames_ ? nullptr : srv_primary_heap_.Get(), srv_heap_)))
        throw std::runtime_error("native frame SRV storage retirement failed");
    if (FAILED(cl_.Restart(storage_frame_))) throw std::runtime_error("native frame command-list reset failed");
    // Retired ownership may serve a different frame slot. The command allocator,
    // descriptors,garbage and their original fences remain attached to the slot.
    // A larger completed arena replaces duplicate smaller storage without any
    // GPU wait or changed upload budget. Never move an arena still used by GPU.
    const bool reuse_upload = CanReuseUploadOwner();
    if (reuse_upload && !shared_upload_.Resource()) ReuseUploadOwner(f, fence_.RefreshCompletedValue(completed));
    // Only the normal adaptive native path permits a command list without an
    // upload arena. Fixed budgets and capture retain their eager ownership.
    if (!f.upload && !SharedUpload(f) && !(reuse_upload && demand_uploads_ &&
                       !UsesSourceStateTables() && !draw_history_.Enabled() && !srv_history_))
        CreateMissingUploadOwner(f);
    // No slices/commands remain here. Grow only after the frame's actual fence,
    // never while a draw is assembling or while the GPU reads the old buffer.
    GrowCompletedUploadFrame(f);
    TryShareCompletedUploads(completed);
    if (f.upload_pages.Count() && reuse_upload && demand_uploads_ &&
        !UsesSourceStateTables() && !draw_history_.Enabled() && !srv_history_) {
        constexpr uint64_t idle_present_limit = 360;
        f.upload_pages.ReleaseIdle(completed, f.fence, true, presents_, idle_present_limit);
    }
    if (!shared_upload_.Resource() && !shared_draining_ &&
        reuse_upload && demand_uploads_ && upload_budget_.adaptive &&
        !UsesSourceStateTables() && !draw_history_.Enabled() && !srv_history_ &&
        quiet_upload_spare_.Adopt(shared_upload_, f, frames_, texture_upload_tail_,
                                  upload_budget_.initial, presents_, completed)) {
        const auto primary = f.capacity;
        for (auto& frame : frames_) {
            frame.map = nullptr;
            frame.upload_gpu = 0;
            frame.used = 0;
            frame.capacity = frame.grow_to = primary;
        }
        ResetSharedUpload(f, completed);
        LOGR("native quiet upload: adopted %llu bytes at present %llu",
             (unsigned long long)primary, (unsigned long long)presents_);
    }
    Begin();
}

void D3D12Backend::CountFps() {
    fps_n_++;
    auto now = std::chrono::steady_clock::now();
    double el = std::chrono::duration<double>(now - fps_t_).count();
    if (el >= 0.5) {
        fps_ = fps_n_ / el;
        fps_n_ = 0;
        fps_t_ = now;
    }
}

void D3D12Backend::LogResourceFootprint() const noexcept {
    try {
        enum class Group { Target, Feedback, Texture, PaletteTexture, Upload, Geometry };
        constexpr const char* names[] = {"target", "feedback", "texture", "palette_texture", "upload", "geometry"};
        struct Owner { Group group; uint64_t last_use; };
        std::unordered_map<ID3D12Resource*, Owner> owners;
        const auto add = [&](ID3D12Resource* resource, Group group, uint64_t last_use) {
            if (!resource) return;
            auto [entry, inserted] = owners.try_emplace(resource, Owner{group, last_use});
            if (!inserted) entry->second.last_use = std::max(entry->second.last_use, last_use);
        };

        uint64_t target_read_bytes = 0, target_read_capacity = 0, upload_pages = 0;
        for (const auto& [_, target] : targets_) {
            add(target.res.Get(), Group::Target, presents_);
            add(target.fb.Get(), Group::Feedback, presents_);
            target_read_bytes += target.read.size();
            target_read_capacity += target.read.capacity();
        }
        for (const auto& [_, texture] : textures_) {
            const auto group = texture.native && (texture.image.flags & ImagePalette)
                ? Group::PaletteTexture : Group::Texture;
            const auto used = texture.UsageFrame();
            add(texture.res.Get(), group, used);
            if (texture.encoded) add(texture.encoded->standalone.Get(), group, used);
        }
        for (const auto& frame : frames_) {
            add(frame.upload.Get(), Group::Upload, presents_);
            upload_pages += frame.upload_pages.Bytes();
        }
        const auto completed = fence_->GetCompletedValue();
        for (unsigned slot = 0; slot < kFrames; ++slot) {
            const auto& frame = frames_[slot];
            LOGR("upload footprint present %llu slot %u reset %u submitted %llu completed %llu created %llu primary_used %llu",
                 (unsigned long long)presents_, slot, unsigned(storage_frame_ == slot),
                 (unsigned long long)frame.fence, (unsigned long long)completed,
                 (unsigned long long)frame.upload_pages.Created(), (unsigned long long)frame.used);
            frame.upload_pages.ObservePages([&](uint64_t bytes, uint64_t used, uint64_t last_use, bool borrowed) {
                LOGR("upload footprint present %llu slot %u page_bytes %llu used_bytes %llu last_use %llu borrowed %u",
                     (unsigned long long)presents_, slot, (unsigned long long)bytes,
                     (unsigned long long)used, (unsigned long long)last_use, unsigned(borrowed));
            });
        }
        add(shared_upload_.Resource(), Group::Upload, presents_);
        for (const auto& arena : geometry_arenas_)
            add(arena->res.Get(), Group::Geometry, presents_);

        struct Footprint { uint64_t count = 0, bytes = 0, cold_bytes = 0, unknown = 0; };
        std::map<std::pair<Group, DXGI_FORMAT>, Footprint> totals;
        temp_recomp::D3D12TextureAllocationSizes sizes;
        for (const auto& [resource, owner] : owners) {
            const auto desc = resource->GetDesc();
            const auto info = sizes.Query(*dev_.Get(), desc);
            auto& total = totals[{owner.group, desc.Format}];
            ++total.count;
            if (!info.SizeInBytes || info.SizeInBytes == UINT64_MAX) {
                ++total.unknown;
                continue;
            }
            total.bytes += info.SizeInBytes;
            if (owner.last_use < presents_ && presents_ - owner.last_use > 600)
                total.cold_bytes += info.SizeInBytes;
        }
        for (const auto& [key, total] : totals)
            LOGR("resource footprint present %llu group %s format %u count %llu required_bytes %llu idle_over_600_frames_bytes %llu unknown %llu",
                 (unsigned long long)presents_, names[unsigned(key.first)], unsigned(key.second),
                 (unsigned long long)total.count, (unsigned long long)total.bytes,
                 (unsigned long long)total.cold_bytes, (unsigned long long)total.unknown);
        const auto pool = small_texture_pool_.Inspect();
        LOGR("resource footprint present %llu cached_textures %zu cached_targets %zu pool_heap_bytes %llu pool_occupied_bytes %llu upload_page_bytes %llu target_read_bytes %llu target_read_capacity %llu",
             (unsigned long long)presents_, textures_.size(), targets_.size(),
             (unsigned long long)pool.heap_bytes, (unsigned long long)pool.occupied_bytes,
             (unsigned long long)upload_pages, (unsigned long long)target_read_bytes,
             (unsigned long long)target_read_capacity);
    } catch (...) {
        LOGW("Resource footprint unavailable");
    }
}

struct NativeResourceCacheCensus {
    size_t textures, targets, shader_blobs, pipelines, blit_pipelines, samplers, native_srvs;
};

void LogPerf(uint64_t arena_capacity, const NativeResourceCacheCensus& caches) {
    static PerfClock::time_point perf_start = PerfClock::now();
    static uint64_t perf_frames = 0;
    perf_frames++;
    double el = PerfMs(perf_start);
    if (el >= 1000.0) {
        Perf& p = g_perf;
        double n = double(perf_frames);
        double host = p.draw + p.clear + p.copy + p.present + p.sync;
        // Existing performance log only:map counts,not allocation bytes or residency.
        // Capture O(1) sizes on the render owner;no GPU query or extra retained resource.
        if(p.typed_gpu_draws)LOGR("perf: native typed GPU inputs frames %llu draws %llu storage_bytes %llu",(unsigned long long)perf_frames,(unsigned long long)p.typed_gpu_draws,(unsigned long long)p.typed_gpu_storage_bytes);
        LOGR("perf: native resource cache textures %zu targets %zu shader_blobs %zu pipelines %zu blit_pipelines %zu samplers %zu native_srvs %zu",
             caches.textures, caches.targets, caches.shader_blobs, caches.pipelines,
             caches.blit_pipelines, caches.samplers, caches.native_srvs);
        LOGR("perf: %.1f fps %.2f ms/frame | host %.2f (draw %.2f: assemble %.2f bind %.2f [check %.2f, upload %.2f] "
             "compile %.2f; clear %.2f copy %.2f sync %.2f present %.2f [swap %.2f wait %.2f]) other %.2f",
             n * 1000.0 / el, el / n, host / n, p.draw / n, p.assemble / n, p.bind / n, p.sig / n, p.texup / n,
             p.compile / n, p.clear / n, p.copy / n, p.sync / n, p.present / n, p.swap / n, p.wait / n,
             (el - host) / n);
        LOGR("perf: title thread per frame: recording %.2f ms, waiting %.2f ms (%.1f waits: read-back %.2f "
             "resource %.2f fence %.2f flush %.2f copy %.2f, next frame %.2f) | in XDK draws %.2f (of it sendstate %.2f) | read-backs waited for: %.1f lock, "
             "%.1f NOOVERWRITE",
             g_perf_capture_ns.exchange(0) / n / 1e6, g_perf_wait_ns.exchange(0) / n / 1e6,
             g_perf_waits.exchange(0) / n, g_perf_wait_kind_ns[0].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[1].exchange(0) / n / 1e6, g_perf_wait_kind_ns[2].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[3].exchange(0) / n / 1e6, g_perf_wait_kind_ns[4].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[5].exchange(0) / n / 1e6, g_perf_hle_ns.exchange(0) / n / 1e6,
             g_perf_sendstate_ns.exchange(0) / n / 1e6, g_perf_sync_block.exchange(0) / n,
             g_perf_sync_late.exchange(0) / n);
        LOGR("perf: recorded geometry drain per frame budget %.1f calls %.3f ms, large %.1f calls %.3f ms",
            g_perf_geometry_wait_calls[0].exchange(0)/n,g_perf_geometry_wait_ns[0].exchange(0)/n/1e6,
            g_perf_geometry_wait_calls[1].exchange(0)/n,g_perf_geometry_wait_ns[1].exchange(0)/n/1e6);
        uint64_t geometry_payload[6];for(unsigned i=0;i<6;++i)geometry_payload[i]=g_perf_indexed_payload[i].exchange(0);
        LOGR("perf: inline vertex fragments per frame %.1f reused %.1f decoded",g_perf_inline_program_cache[0].exchange(0)/n,g_perf_inline_program_cache[1].exchange(0)/n);
        LOGR("perf: indexed payload per frame %.1f draws geometry %.3f MB retained %.3f MB unique %.3f MB, duplicate-only-large %.1f unique-large %.1f",
            geometry_payload[0]/n,geometry_payload[1]/n/1048576.,geometry_payload[2]/n/1048576.,geometry_payload[3]/n/1048576.,geometry_payload[4]/n,geometry_payload[5]/n);
        if(temp_recomp::GeometrySourceCache::Enabled()||temp_recomp::GeometrySourceCache::ProducerEnabled()){
            using C=temp_recomp::GeometrySourceCache;uint64_t q[C::MetricCount];
            for(unsigned i=0;i<C::MetricCount;++i)q[i]=C::metrics[i].exchange(0,std::memory_order_relaxed);
            LOGR("perf: native geometry cache frames %llu reads %llu cpu_hits %llu gpu_hits %llu empty %llu collision %llu changed %llu expired %llu unqualified %llu budget_refused %llu stored %llu avoided_bytes %llu metadata %llu",
                static_cast<unsigned long long>(perf_frames),static_cast<unsigned long long>(q[0]),static_cast<unsigned long long>(q[1]),static_cast<unsigned long long>(q[2]),static_cast<unsigned long long>(q[3]),static_cast<unsigned long long>(q[4]),static_cast<unsigned long long>(q[5]),static_cast<unsigned long long>(q[6]),static_cast<unsigned long long>(q[7]),static_cast<unsigned long long>(q[8]),static_cast<unsigned long long>(q[9]),static_cast<unsigned long long>(q[10]),static_cast<unsigned long long>(C::metadata.load(std::memory_order_relaxed)));
        }
        if(temp_recomp::GeometrySourceCensus::Enabled()){
            using C=temp_recomp::GeometrySourceCensus;uint64_t q[C::MetricCount];
            for(unsigned i=0;i<C::MetricCount;++i)q[i]=C::metrics[i].exchange(0,std::memory_order_relaxed);
            LOGR("perf: geometry version census frames %llu reads %llu repeated %llu cold %llu collision %llu changed %llu uncertified %llu ineligible %llu budget_refused %llu ns %llu repeated_ns %llu bytes %llu repeated_bytes %llu metadata %llu",
                static_cast<unsigned long long>(perf_frames),static_cast<unsigned long long>(q[0]),static_cast<unsigned long long>(q[1]),static_cast<unsigned long long>(q[2]),static_cast<unsigned long long>(q[3]),static_cast<unsigned long long>(q[4]),static_cast<unsigned long long>(q[5]),static_cast<unsigned long long>(q[6]),static_cast<unsigned long long>(q[7]),static_cast<unsigned long long>(q[8]),static_cast<unsigned long long>(q[9]),static_cast<unsigned long long>(q[10]),static_cast<unsigned long long>(q[11]),static_cast<unsigned long long>(C::retained_metadata.load(std::memory_order_relaxed)));
        }
        if(temp_recomp::VertexInputCensus::Enabled()){
            uint64_t q[12];for(unsigned i=0;i<12;++i)q[i]=temp_recomp::VertexInputCensus::values[i].exchange(0,std::memory_order_relaxed);
            LOGR("perf: indexed input census frames %llu raw %llu other %llu all22 %llu ns_raw %llu ns_other %llu ns_all22 %llu vertices_raw %llu vertices_other %llu vertices_all22 %llu bytes_raw %llu bytes_other %llu bytes_all22 %llu",
                static_cast<unsigned long long>(perf_frames),static_cast<unsigned long long>(q[0]),static_cast<unsigned long long>(q[1]),static_cast<unsigned long long>(q[2]),
                static_cast<unsigned long long>(q[3]),static_cast<unsigned long long>(q[4]),static_cast<unsigned long long>(q[5]),static_cast<unsigned long long>(q[6]),static_cast<unsigned long long>(q[7]),static_cast<unsigned long long>(q[8]),static_cast<unsigned long long>(q[9]),static_cast<unsigned long long>(q[10]),static_cast<unsigned long long>(q[11]));
            for(auto&entry:temp_recomp::VertexInputCensus::refusals){
                const auto key=entry.key.load(std::memory_order_acquire),calls=entry.calls.exchange(0,std::memory_order_relaxed),ns=entry.ns.exchange(0,std::memory_order_relaxed);
                if(calls||ns)LOGR("perf: indexed input refusal type %u stride %u calls %llu ns %llu",unsigned(key>>32),unsigned(uint32_t(key)),static_cast<unsigned long long>(calls),static_cast<unsigned long long>(ns));
            }
            uint64_t missing[4];for(unsigned i=0;i<4;++i)missing[i]=temp_recomp::VertexInputCensus::missing[i].exchange(0,std::memory_order_relaxed);
            LOGR("perf: indexed input refusal missing calls %llu ns %llu full_calls %llu full_ns %llu",static_cast<unsigned long long>(missing[0]),static_cast<unsigned long long>(missing[1]),static_cast<unsigned long long>(missing[2]),static_cast<unsigned long long>(missing[3]));
        }
        LOGR("perf: empty GPU flushes reused %llu",static_cast<unsigned long long>(p.empty_flush_reuses));
        LOGR("perf: native fence observations frames %llu ordered %llu concurrent %llu",static_cast<unsigned long long>(n),
            static_cast<unsigned long long>(g_perf_fence_observation_calls[0].exchange(0)),static_cast<unsigned long long>(g_perf_fence_observation_calls[1].exchange(0)));
        LOGR("perf: native GPU submissions frames %llu batches %llu query_ends %llu demand_reads %llu demand_waits %llu",
            static_cast<unsigned long long>(n),static_cast<unsigned long long>(p.native_submissions),static_cast<unsigned long long>(p.visibility_ends),
            static_cast<unsigned long long>(p.visibility_read_submissions),static_cast<unsigned long long>(p.visibility_wait_submissions));
        for (unsigned i = 0; i < unsigned(GpuWaitReason::Count); ++i) {
            const auto& metric = p.gpu_waits[i];
            if (metric.calls) LOGR("perf: native GPU completion reason %s calls %llu total_ms %.3f max_ms %.3f",
                kGpuWaitNames[i], static_cast<unsigned long long>(metric.calls),
                metric.milliseconds, metric.longest_ms);
            if(metric.spin_attempts)LOGR("perf: native GPU completion spin reason %s attempts %llu checks %llu completed %llu exhausted %llu event_waits %llu",
                kGpuWaitNames[i],static_cast<unsigned long long>(metric.spin_attempts),static_cast<unsigned long long>(metric.spin_checks),static_cast<unsigned long long>(metric.spin_completed),static_cast<unsigned long long>(metric.spin_exhausted),static_cast<unsigned long long>(metric.event_waits));
            if(metric.refresh_hints)LOGR("perf: native GPU completion refresh hint reason %s calls %llu",kGpuWaitNames[i],static_cast<unsigned long long>(metric.refresh_hints));
            if(metric.probe_timeouts||metric.probe_ready_after_timeout)
                LOGR("perf: native GPU completion probe reason %s timeouts %llu ready_after_timeout %llu",
                    kGpuWaitNames[i],static_cast<unsigned long long>(metric.probe_timeouts),static_cast<unsigned long long>(metric.probe_ready_after_timeout));
        }
        LOGR("perf: render draw split: targets %.2f pso %.2f consts %.2f views %.2f geom %.2f (assemble %.2f bind %.2f)",
             p.tgt / n, p.pso / n, p.consts / n, p.views / n, p.geom / n, p.assemble / n, p.bind / n);
        LOGR("perf: native draw validation %.4f ms/frame (outside draw split)",p.validation/n);
        LOGR("perf: view split: srv %.4f uv %.4f samplers %.4f tables %.4f dynamic %.4f ms/frame",
             p.view_srv/n,p.view_uv/n,p.view_samplers/n,p.view_tables/n,p.view_dynamic/n);
        LOGR("perf: per frame %.0f draws (%.0f raw) %.0fk verts %.1f MB upload %.1f overflow | %.0f checks %.2f MB "
             "hashed | %.1f tex uploads %.2f MB, %.1f new tex, %.1f new targets, %.1f target uploads, %.1f shrinks, "
             "%.1f read-backs %.1f late | %llu shaders %llu psos this second | %llu shader disk hits",
             p.draws / n, p.raw / n, p.verts / n / 1000.0, p.upload / n / 1048576.0, p.overflow / n, p.sigs / n,
             p.sig_bytes / n / 1048576.0, p.texups / n, p.texup_bytes / n / 1048576.0, p.newtex / n,
             p.targets / n, p.rtups / n, p.shrinks / n, p.syncs / n, p.lates / n,
             (unsigned long long)p.shaders, (unsigned long long)p.psos, (unsigned long long)p.shader_disk_hits);
        if(SnapshotStorageReuse()){
            const auto storage=GetSnapshotStorageStats();
            LOGR("perf: snapshot storage frames %llu requests %llu reused %llu requested_bytes %llu reused_bytes %llu returned %llu dropped %llu evicted %llu idle_bytes %zu peak_bytes %zu idle_buffers %zu",
                 (unsigned long long)n,(unsigned long long)storage.requests,(unsigned long long)storage.reused,
                 (unsigned long long)storage.requested_bytes,(unsigned long long)storage.reused_bytes,
                 (unsigned long long)storage.returned,(unsigned long long)storage.dropped,
                 (unsigned long long)storage.evicted,storage.retained_bytes,storage.peak_retained_bytes,storage.retained_buffers);
        }
        LOGR("perf: vertex layout interval %llu native %llu reference",(unsigned long long)p.native_vertex_layout_draws,(unsigned long long)p.source_vertex_layout_draws);
        LOGR("perf: native vertex programs per frame %.1f reference %.1f", p.native_vertex_program_draws/n,p.source_vertex_program_draws/n);
        LOGR("perf: vertex program interval %llu native %llu reference", (unsigned long long)p.native_vertex_program_draws,(unsigned long long)p.source_vertex_program_draws);
        if (p.shaders || p.shader_disk_hits)
            LOGR("perf: shader preparation %.3f ms total | %llu compiles %llu disk hits", p.compile,
                 (unsigned long long)p.shaders, (unsigned long long)p.shader_disk_hits);
        LOGR("perf: upload arena peak %llu of %llu bytes per buffer (maximum capacity)",
             (unsigned long long)p.upload_peak, (unsigned long long)arena_capacity);
        LOGR("perf: texture view tables per frame %.0f reused %.0f created (%.0f descriptors)",
             p.srv_hits / n, p.srv_misses / n, p.srv_misses * 4.0 / n);
        LOGR("perf: native sampler table selection per frame %.0f reused %.0f resolved",p.sampler_table_hits/n,p.sampler_table_misses/n);
        LOGR("perf: native host vertex draws per frame %.0f, source %.2f MB",
             p.host_draws / n, p.host_bytes / n / 1048576.0);
        LOGR("perf: native bound stream captures per frame %.0f, legacy address fallbacks %.0f",
             g_perf_native_streams.exchange(0) / n, g_perf_stream_fallbacks.exchange(0) / n);
        LOGR("perf: native sampler preparations per frame %.1f", g_perf_sampler_prepares.exchange(0) / n);
        LOGR("perf: native palette bindings per frame %.1f, P8 reads %.1f", double(g_perf_native_palettes.exchange(0)) / n, double(p.native_palette_reads) / n);
        LOGR("perf: copy interval %llu CPU %llu GPU %llu reference %llu skipped",(unsigned long long)p.native_cpu_copies,(unsigned long long)p.native_gpu_copies,(unsigned long long)p.reference_copies,(unsigned long long)p.native_copy_skips);
        LOGR("perf: surface upload interval %llu images %llu skips %llu reference",(unsigned long long)p.native_surface_uploads,(unsigned long long)p.native_surface_upload_skips,(unsigned long long)p.surface_upload_fallbacks);
        LOGR("perf: native surface uploads per frame %.1f images %.1f skips %.1f reference",double(p.native_surface_uploads)/n,double(p.native_surface_upload_skips)/n,double(p.surface_upload_fallbacks)/n);
        LOGR("perf: native surface targets per frame %.1f",double(p.native_surface_targets)/n);
        LOGR("perf: native image binds per frame %.1f, target aliases %.1f",double(p.native_images)/n,double(p.native_image_targets)/n);
        LOGR("perf: native surface memory per frame %.1f checks %.1f signatures %.1f writes",double(g_surface_memory_perf.checks)/n,double(g_surface_memory_perf.signatures)/n,double(g_surface_memory_perf.writes.exchange(0))/n);
        g_surface_memory_perf.checks=g_surface_memory_perf.signatures=0;
        LOGR("perf: draw constants per frame %.0f of %.0f bytes", p.constant_bytes / n, p.constant_full_bytes / n);
        LOGR("perf: native direct texture uploads per frame %.1f levels %.0f bytes (temporary CPU copies bypassed)",
             p.direct_tex_levels / n, p.direct_tex_bytes / n);
        if(auto* observer=temp_recomp::UniformCallerObservation(true)) {
            const auto observed=observer->Snapshot();
            LOGR("perf: uniform callers cumulative rows %llu overflow %llu unclassified %llu",
                (unsigned long long)observed.size,(unsigned long long)observed.overflow,(unsigned long long)observed.unclassified);
            for(size_t i=0;i<observed.size;++i) {
                const auto& row=observed.rows[i];
                LOGR("perf: uniform caller cumulative return %08X first %u words %u calls %llu",row.caller,row.first,row.words,(unsigned long long)row.calls);
            }
        }
        const auto source=temp_recomp::TakeSourceGraphics();
        LOGR("perf: source graphics interval walks %llu words %llu constant_packets %llu constant_words %llu attribute_words %llu immediate_draws %llu unknown_words %llu stops %llu native_constant_calls %llu native_constant_vectors %llu endpush_calls %llu walk_ns %llu",
             static_cast<unsigned long long>(source[0]),static_cast<unsigned long long>(source[1]),
             static_cast<unsigned long long>(source[2]),static_cast<unsigned long long>(source[3]),
             static_cast<unsigned long long>(source[4]),static_cast<unsigned long long>(source[5]),
             static_cast<unsigned long long>(source[6]),static_cast<unsigned long long>(source[7]),
             static_cast<unsigned long long>(source[8]),static_cast<unsigned long long>(source[9]),
             static_cast<unsigned long long>(source[10]),static_cast<unsigned long long>(source[11]));
        using SourceMetric=temp_recomp::SourceGraphicsMetric;
        auto source_value=[&](SourceMetric metric){return static_cast<unsigned long long>(source[unsigned(metric)]);};
        if(source_value(SourceMetric::TextureCaptureCalls))
            LOGR("perf: inline texture reuse frames %llu captures %llu stage_hits %llu stage_misses %llu other_stage_hits %llu queued_hits %llu empty %llu collisions %llu expired %llu changed %llu snapshots %llu bytes %llu resident_hits %llu",
                static_cast<unsigned long long>(perf_frames),source_value(SourceMetric::TextureCaptureCalls),source_value(SourceMetric::TextureStageHits),source_value(SourceMetric::TextureStageMisses),source_value(SourceMetric::TextureOtherStageHits),source_value(SourceMetric::TextureQueuedHits),source_value(SourceMetric::TextureQueuedEmpty),source_value(SourceMetric::TextureQueuedCollision),source_value(SourceMetric::TextureQueuedExpired),source_value(SourceMetric::TextureQueuedChanged),source_value(SourceMetric::TextureSnapshots),source_value(SourceMetric::TextureSnapshotBytes),source_value(SourceMetric::TextureResidentHits));
        if(source_value(SourceMetric::TextureCaptureCalls))
            LOGR("perf: native resident image lookups %llu empty %llu collisions %llu shape %llu proof_missing %llu proof_failed %llu resource_expired %llu hits %llu palette_changed %llu palette_hits %llu",
                source_value(SourceMetric::TextureResidentLookups),source_value(SourceMetric::TextureResidentEmpty),source_value(SourceMetric::TextureResidentCollision),source_value(SourceMetric::TextureResidentShape),source_value(SourceMetric::TextureResidentProofMissing),source_value(SourceMetric::TextureResidentProofFailed),source_value(SourceMetric::TextureResidentResourceExpired),source_value(SourceMetric::TextureResidentHits),source_value(SourceMetric::TextureResidentPaletteChanged),source_value(SourceMetric::TextureResidentPaletteHits));
        if(source_value(SourceMetric::TextureCaptureCalls)||source_value(SourceMetric::TextureSnapshotTextureRecords)||source_value(SourceMetric::TextureSnapshotTargetRecords)||source_value(SourceMetric::TextureSnapshotTargetUploads))
            LOGR("perf: texture snapshot uses frames %llu texture_records %llu texture_bytes %llu target_records %llu target_bytes %llu target_upload_records %llu target_upload_bytes %llu mixed_records %llu mixed_bytes %llu",
                static_cast<unsigned long long>(perf_frames),source_value(SourceMetric::TextureSnapshotTextureRecords),source_value(SourceMetric::TextureSnapshotTextureBytes),source_value(SourceMetric::TextureSnapshotTargetRecords),source_value(SourceMetric::TextureSnapshotTargetBytes),source_value(SourceMetric::TextureSnapshotTargetUploads),source_value(SourceMetric::TextureSnapshotTargetUploadBytes),source_value(SourceMetric::TextureSnapshotMixedUses),source_value(SourceMetric::TextureSnapshotMixedBytes));
        if(source_value(SourceMetric::TextureCaptureCalls))
            LOGR("perf: texture snapshot formats frames %llu palette_records %llu palette_bytes %llu",static_cast<unsigned long long>(perf_frames),source_value(SourceMetric::TextureSnapshotPaletteRecords),source_value(SourceMetric::TextureSnapshotPaletteBytes));
        LOGR("perf: source constant sizes walk4 %llu walk8 %llu walk12 %llu walk16 %llu walk20 %llu walk24 %llu walk28 %llu walk32 %llu walk64 %llu walk_other %llu inline_fallbacks %llu inline_fallbacks_over32 %llu inline_native_rewinds %llu inline_native_large %llu",
             source_value(SourceMetric::ConstantPackets4),source_value(SourceMetric::ConstantPackets8),
             source_value(SourceMetric::ConstantPackets12),source_value(SourceMetric::ConstantPackets16),
             source_value(SourceMetric::ConstantPackets20),source_value(SourceMetric::ConstantPackets24),
             source_value(SourceMetric::ConstantPackets28),source_value(SourceMetric::ConstantPackets32),
             source_value(SourceMetric::ConstantPackets64),source_value(SourceMetric::ConstantPacketsOther),
             source_value(SourceMetric::InlineFallbackCalls),source_value(SourceMetric::InlineFallbackOver32),
             source_value(SourceMetric::InlineNativeRewinds),source_value(SourceMetric::InlineNativeLargeCalls));
        LOGR("perf: native constant buffers calls %llu packets %llu vectors %llu words %llu",
             source_value(SourceMetric::NativeConstantBufferCalls),source_value(SourceMetric::NativeConstantBufferPackets),
             source_value(SourceMetric::NativeConstantBufferVectors),source_value(SourceMetric::NativeConstantBufferWords));
        LOGR("perf: source native attributes calls %llu words %llu rewinds %llu fallbacks %llu",
             source_value(SourceMetric::NativeAttributeCalls),source_value(SourceMetric::NativeAttributeWords),
             source_value(SourceMetric::NativeAttributeRewinds),source_value(SourceMetric::AttributeFallbackCalls));

        LOGR("perf: native attribute primitive active_calls %llu emitted_vertices %llu",
             source_value(SourceMetric::NativeAttributeActiveCalls),source_value(SourceMetric::NativeAttributeEmittedVertices));
        LOGR("perf: native attribute packets calls %llu words %llu",
             source_value(SourceMetric::NativeAttributePacketCalls),source_value(SourceMetric::NativeAttributePacketWords));
        LOGR("perf: native attribute packet kinds float4 %llu float2 %llu unorm8 %llu position3 %llu position4 %llu",
             source_value(SourceMetric::NativeAttributePacketFloat4),source_value(SourceMetric::NativeAttributePacketFloat2),
             source_value(SourceMetric::NativeAttributePacketUnorm8),source_value(SourceMetric::NativeAttributePacketPosition3),
             source_value(SourceMetric::NativeAttributePacketPosition4));
        LOGR("perf: native signed attribute packet kinds sint16x2 %llu sint16x4 %llu",
             source_value(SourceMetric::NativeAttributePacketSint16x2),source_value(SourceMetric::NativeAttributePacketSint16x4));
        LOGR("perf: immediate layout creations native %llu source %llu",
             source_value(SourceMetric::ImmediateNativeLayouts),source_value(SourceMetric::ImmediateSourceLayouts));
        LOGR("perf: HLE immediate interval draws %llu vertices %llu packed_words %llu",
             source_value(SourceMetric::HleImmediateDraws),source_value(SourceMetric::HleImmediateVertices),
             source_value(SourceMetric::HleImmediatePackedWords));
        LOGR("perf: source time wait interval calls %llu resource_helper %llu kind2 %llu kind16 %llu other_kinds %llu native_access %llu access_fallback %llu",
             source_value(SourceMetric::SourceTimeWaitCalls),source_value(SourceMetric::SourceResourceTimeWaitCalls),
             source_value(SourceMetric::SourceTimeWaitKind2),source_value(SourceMetric::SourceTimeWaitKind16),
             source_value(SourceMetric::SourceTimeWaitOtherKinds),source_value(SourceMetric::NativeResourceAccessCalls),
             source_value(SourceMetric::ResourceAccessFallbackCalls));
        const auto batches=temp_recomp::g_native_attribute_batch_traffic.Take();
        uint64_t batch_entries=0,batch_planned=0;
        for(const auto& row:batches.rows)if(row.entries){
            batch_entries+=row.entries;batch_planned+=row.entries*row.planned_calls;
            LOGR("perf: native attribute batch site %08X planned_calls %u entries %llu",row.site,row.planned_calls,(unsigned long long)row.entries);
        }
        LOGR("perf: native attribute batch interval entries %llu planned_calls %llu overflow_entries %llu invalid_entries %llu",
             (unsigned long long)batch_entries,(unsigned long long)batch_planned,(unsigned long long)batches.overflow,(unsigned long long)batches.invalid);



        g_perf = Perf{};
        perf_start = PerfClock::now();
        perf_frames = 0;
    }
}

void D3D12Backend::PresentFrame(const Surface& front, bool paced) {
    using Observation = temp_recomp::D3D12FrameObservation;
    const uint64_t observe_begin = frame_observation_ ? frame_observation_->Begin() : 0;
    device_work_dirty_=true;
    if(!UsesSourceStateTables())ValidateNativeSurface(front,SupportsHostSurfaceTargets());
    if(native_record_control_&&native_recording_)FinishNativeRecording(front);
    TEMP_XBE_ZONE("Native D3D12 Present");
    PerfScope perf_present{g_perf.present};
    if (cap_) {
        FinishCapture(front);
        temp_recomp::FramePause::EndStep();  // a paused title holds on the frame just captured
    } else if (g_capture.exchange(false) && CaptureOn()) {
        StartCapture();
    }
    ResizeSwap();
    Target* t = FindTarget(front, false);
    // A first CPU-only scanout has no prior target to dirty. Its captured
    // image is initial content, not a change relative to the newly seeded
    // signature. Existing GPU-rendered targets must keep their native pixels.
    const bool initial_image = !t && SurfaceStorageBound(front.storage);
    if (!t) t = EnsureTarget(front, false);
    if (t) {
        if (initial_image) t->scanout_seed_pending = true;
        if (t->drawn) t->scanout_seed_pending = false;
        if (t->scanout_seed_pending) {
            // A retry must seed the existing target even though its baseline
            // metadata was filled in when the resource was created.
            UploadTarget(*t, front);
            t->scanout_seed_pending = false;
        } else {
            UploadCpuTargetWrites(*t, front);
        }
    }
    if (t) Resolve(*t);
    PrepareGammaRamp();

    uint32_t bi = display_.CurrentBufferIndex();
    DrawFrame(t, bi);
    RetireReclaimedTargetMirrors();
    SweepReclaimedTextureCohorts(presents_ + 1);
    Submit(false);
    reclaimed_textures_.Seal(CurrentFrame().fence);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    DrainInputSnapshots(fence_.Submitted());
#endif
    const bool vsync = paced && host_bindings_.vsync;
    const uint64_t observe_submitted = observe_begin ? Observation::Now() : 0;
    // Title-side pacing only schedules the batch: variable renderer work still
    // follows it. Wait once, after preparation/submission and before display.
    if (paced && pace_before_present_) {
        TEMP_XBE_ZONE("Native display frame cap");
        const guest_execution::Park parked;
        host_.Pace();
    }
    TEMP_XBE_FRAME();
    auto perf_swap = PerfStart();
    const uint64_t observe_present_start = observe_begin ? Observation::Now() : 0;
    HRESULT present_status;
    {
        TEMP_XBE_ZONE("Native DXGI Present");
        const guest_execution::Park parked;
        present_status = display_.Present(vsync);
        if(FAILED(present_status))
            throw std::runtime_error("Native DXGI presentation failed");
    }
    // Paused for a capture: the frame just shown stays up and the title, one frame ahead at most, waits for this
    // present. Held at the same point as the display wait above, outside every lock the window thread takes. An
    // asked-for pause takes hold once a shown frame says PAUSED.
    temp_recomp::FramePause::Presented(pause_shown_ || !capture_notices_);
    if (temp_recomp::FramePause::Held()) {
        TEMP_XBE_ZONE("Native frame pause");
        const guest_execution::Park parked;
        HoldPaused(t);
    }
    const uint64_t observe_presented = observe_begin ? Observation::Now() : 0;
    PerfAdd(g_perf.swap, perf_swap);

    if (reclaimed_textures_.PendingDuplicateCount())
        reclaimed_textures_.RetireCompletedDuplicates(fence_->GetCompletedValue());
    presents_++;
    presents_seen_.store(presents_);
    frame_++;
    TrimDiscardedSnapshots();
    TrimColdLateReadbackStorage(presents_);
    storage_frame_=(storage_frame_+1)%kFrames;
    ReleaseOldTextures();
    image_resource_srvs_.Reap();
    ResetFrame();
    if (observe_begin)
        frame_observation_->Record({presents_, observe_begin, observe_submitted, observe_present_start,
                                    observe_presented, Observation::Now(), present_status});
    if (presents_ == resource_footprint_frame_) LogResourceFootprint();
    if (presents_ == host_heap_frames_[0] || presents_ == host_heap_frames_[1]) {
        const auto frame = static_cast<unsigned long long>(presents_);
        const auto snapshots = GetSnapshotStorageStats();
        size_t frame_staging = 0;
        for (const auto& slot : frames_) {
            frame_staging += slot.garbage.capacity() * sizeof(slot.garbage[0]);
            frame_staging += slot.array_slices.capacity() * sizeof(slot.array_slices[0]);
            frame_staging += slot.geometry_resources.capacity() * sizeof(slot.geometry_resources[0]);
            frame_staging += slot.srv_spills.capacity() * sizeof(slot.srv_spills[0]);
        }
        LOGR("SDK render memory present %llu texture_nodes %zu texture_values %zu snapshot_buffers %zu snapshot_payload %zu snapshot_idle %zu frame_owner_storage %zu geometry_cache_slots %zu",
             frame, textures_.size(), textures_.size() * sizeof(decltype(textures_)::value_type),
             live_snapshot_payload.buffers.load(std::memory_order_relaxed),
             live_snapshot_payload.capacity.load(std::memory_order_relaxed), snapshots.retained_bytes,
             frame_staging, geometry_cache_.capacity());
        temp_recomp::HostHeapSizeHistogram histogram;
        const auto heap = temp_recomp::ObserveDefaultHostHeap([&](const temp_recomp::HostHeapAllocation& allocation) {
            LOGR("host heap allocation present %llu base %p extent %zu committed %zu payload %zu blocks %zu",
                 frame, reinterpret_cast<void*>(allocation.base), allocation.extent, allocation.committed,
                 allocation.payload, allocation.blocks);
        }, &histogram);
        if (!heap.status) histogram.ForEach([&](size_t lower, size_t upper, size_t blocks, size_t bytes) {
            LOGR("host heap size present %llu lower %zu upper %zu blocks %zu payload %zu",
                 frame, lower, upper, blocks, bytes);
        });
        LOGR("host heap observation present %llu entries %zu unclassified %zu status %lu",
             frame, heap.entries, heap.unclassified, heap.status);
    }
    CountFps();
    if (diag::Perf()) {
        uint64_t maximum = 0;
        for (const auto& f : frames_) maximum = std::max(maximum, f.capacity);
        LogPerf(maximum, {textures_.size(), targets_.size(), shader_bytecode_.Size(), psos_.size(),
                          blit_psos_.size() + fullscreen_pipelines_.size(), samplers_.size() + blit_sampler_slot_.has_value(), image_resource_srvs_.size()});
    }
    ApplySettings();
    if(draw_history_.Enabled())draw_history_.EndFrame(frame_-1);
    if(native_record_control_&&!native_record_control_->started)PollNativeRecording();
    // Old draws have been submitted; the next batch observes one policy.
    if(sampler_comparison_)if(const auto changed=sampler_comparison_->Poll()){
        reuse_sampler_tables_=*changed==temp_recomp::InlineConstantPolicy::NativeRequired;
        sampler_table_.Invalidate();
        LOGR("native sampler table comparison policy: %s",temp_recomp::InlineConstantPolicyName(*changed));
    }
}

void D3D12Backend::ApplySettings() {
    const auto [want, wide] = host_.RenderShape(guest_h_);
    bool remake = ext_ && ext_->Settings();
    if (std::fabs(want - scale_) > 1e-4f || std::fabs(wide - widen_) > 1e-4f || remake) {
        if (!ext_) {
            if (!RescaleTargets(want, wide)) host_.RenderScaleRefused(scale_);
            return;
        }
        Submit(true, GpuWaitReason::DisplayChange);
        for (auto& [key, tg] : targets_) target_views_.Return(tg.depth, tg.view);
        feedback_region_.Reset();
        averaged_sources_.clear();
        targets_.clear();
        target_usage_.Clear();
        scale_ = want;
        widen_ = wide;
        if (ext_) ext_->Reset(*this);
        bound_rt_ = bound_ds_ = nullptr;
    }
}

// Every target again at the new scale, with its picture: the title may have drawn one once and only sampled it since.
// False when the GPU has no room for them; everything then stays as it was.
bool D3D12Backend::RescaleTargets(float scale, float widen) {
    // A title's open occlusion count must not see the copies.
    const auto counting = visibility_reports_.SuspendCapture(OrderedList());
    if (counting.value) device_work_dirty_ = true;
    const auto resume = [&] {
        if (!counting.value) return;
        visibility_reports_.ResumeCapture(counting, OrderedList(), fence_->GetCompletedValue(),
            [&](uint64_t value) { WaitFence(value, GpuWaitReason::DeviceFence); });
        device_work_dirty_ = true;
    };
    Flush();
    for (auto at = targets_.begin(); at != targets_.end();) {
        const auto target = at++;
        if (TargetBackingReclaimed(target->second)) ReleaseTarget(target);
    }
    const float old_scale = std::exchange(scale_, scale), old_widen = std::exchange(widen_, widen);
    std::vector<Target> made;
    made.reserve(targets_.size());
    for (const auto& [key, target] : targets_) {
        Target next;
        next.depth = target.depth;
        next.depth_storage = target.depth_storage;
        next.fmt = target.fmt;
        next.gw = target.gw;
        next.gh = target.gh;
        SetTargetDimensions(next, scale_);
        if (!AllocateTarget(next)) {
            scale_ = old_scale;
            widen_ = old_widen;
            resume();
            return false;
        }
        made.push_back(std::move(next));
    }
    size_t index = 0;
    for (auto& [key, target] : targets_) {
        Target& next = made[index++];
        RetainedGpuTarget old;
        old.resource = std::move(target.res);
        old.width = target.w;
        old.height = target.h;
        old.x_offset = target.dx;
        old.format = target.fmt;
        old.state = target.state;
        feedback_region_.Dirty(old.resource.Get());
        if (target.fb) CurrentFrame().garbage.push_back(std::move(target.fb));
        target.fb_state = D3D12_RESOURCE_STATE_COPY_DEST;
        target.srv_source = target.feedback_srv_source = {};
        std::erase(averaged_sources_, old.resource.Get());
        target.down_from = nullptr;
        target.res = std::move(next.res);
        target.state = next.state;
        target.w = next.w;
        target.h = next.h;
        target.dx = next.dx;
        // The GPU is idle and reads the old picture through its own view, so the target's view can be written over.
        const auto view = target.depth ? target_views_.Depth(target.view) : target_views_.Color(target.view);
        temp_recomp::CreateD3D12RenderTargetView(*dev_.Get(), target.res.Get(), view,
            target.depth ? target.depth_storage : DXGI_FORMAT_UNKNOWN, List());
        ReprojectRetainedTarget(old, target, {}, false);
    }
    feedback_region_.Reset();
    bound_rt_ = bound_ds_ = nullptr;
    Flush();
    visibility_reports_.SetRenderScale(scale_);
    resume();
    LOGI("d3d12: render scale %.3f from %.3f, %zu targets kept", scale_, old_scale, targets_.size());
    return true;
}

bool NeedsGuestColorProjection(const Target& target, bool crop_guest_view) noexcept {
    return target.w != target.gw || target.h != target.gh || target.fmt != kBgra || crop_guest_view;
}

// the target resolved, then shrunk with o when it is not guest sized BGRA; res null on failure
D3D12Backend::CopySource D3D12Backend::PrepareCopySource(Target& t, const ShrinkOptions& o) {
    Resolve(t);
    CopySource out{t.res.Get(), nullptr};
    const bool crop_guest_view = t.native_memory && !ext_ && t.dx != 0;
    if (NeedsGuestColorProjection(t, crop_guest_view)) {
        auto options = o;
        if (crop_guest_view) {
            const float wide = float(t.gw) + 2 * t.dx;
            options.u_offset = t.dx / wide;
            options.u_scale = float(t.gw) / wide;
        }
        out.down = Shrink(t.res.Get(), t.state, t.fmt, t.gw, t.gh, options);
        out.res = out.down.Get();
    } else {
        Transition(t.res.Get(), t.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    }
    return out;
}

// long unused: the title freed it and other data is at this address now
bool D3D12Backend::TargetStale(uint32_t data) const {
    return frame_ - target_usage_.LastFrame(data) > kStaleFrames;
}

// the CPU reads a surface the GPU drew: bring the pixels back
void D3D12Backend::Sync(uint32_t data, uint32_t size) {
    SyncColor(data, size, false);
}

void D3D12Backend::SyncColor(uint32_t data, uint32_t size, bool exact) {
    device_work_dirty_=true;
    TEMP_XBE_ZONE("Native D3D12 Sync");
    auto it = targets_.find(TargetMapKey(data, false));
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    auto observe=[&](uint32_t reason,const Target*target,temp_recomp::SurfaceMemoryView memory,std::span<const uint8_t>pixels={}){auto*op=temp_recomp::consumer_operation_scope;if(!op||!op->sink||op->opcode!=7||!op->sequence)return;uint32_t flags=target&&target->native_memory?1u:0u;if(target&&target->w==target->gw&&target->h==target->gh&&target->dx==0&&target->range==1&&target->res->GetDesc().Format==DXGI_FORMAT_B8G8R8A8_UNORM)flags|=2;uint32_t generation=0;if(target&&target->native_memory&&target->captured_memory.data&&target->captured_memory.data==memory.bytes.data()&&target->captured_memory.pitch==memory.pitch&&target->captured_memory.bytes==memory.bytes.size())generation=target->input_backing_generation;
        op->sink->ReadbackOutcome(op->sequence,reason,data,size,target?target->gw:0,target?target->gh:0,memory.pitch,memory.bytes.size(),flags,memory.bytes.data(),pixels,generation);};
    if (it == targets_.end() || !it->second.drawn || (!exact && TargetStale(data))){observe(1,nullptr,{});return;}
#else
    if (it == targets_.end() || !it->second.drawn || (!exact && TargetStale(data))) return;
#endif
    Target& t = it->second;
    if (TargetMirrorReleased(t)) {
        if (exact) throw std::logic_error("Aliased color backing was released");
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        observe(5, &t, {});
#endif
        return;
    }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    const auto observed_memory=it->second.native_memory?TargetMemory(it->second):temp_recomp::SurfaceMemoryView{};
    if(IsPackedColorBacking(it->second.captured_memory)||!(it->second.native_memory?NativeSurfaceReadBackFits(observed_memory,data,it->second.gw,it->second.gh,size):ReadBackFits(data,it->second.gw,it->second.gh,size))){if(exact)throw std::logic_error("Unsafe aliased color publication");observe(2,&it->second,observed_memory);return;}
#else
    if (!TargetReadBackFits(it->second, size)) {
        if (exact) throw std::logic_error("Unsafe aliased color publication");
        return;
    }
#endif
    PerfScope perf_sync{g_perf.sync};
    g_perf.syncs++;
    if (diag::Perf()) {
        LOG_FIRST(16, "perf: read-back of %08X (%ux%u guest, %ux%u host)", data, it->second.gw, it->second.gh,
                  it->second.w, it->second.h);
    }
    ComPtr<ID3D12Resource> projection_owner;
    if (!exact && NeedsGuestColorProjection(t, t.native_memory && t.dx != 0))
        projection_owner = TryShareLateProjection(t);
    CopySource src = exact ? PrepareAliasedColorCopy(t) : PrepareCopySource(t, {.into = projection_owner.Get()});
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (!src.res){observe(3,&t,{});return;}
#else
    if (!src.res) return;
#endif
    ReadbackMapping mapped;
    if (FAILED(ReadBack(src.res, mapped, true))) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        observe(4, &t, {});
#endif
        throw std::runtime_error("Native target readback failed");
    }
    const auto memory = t.native_memory ? TargetMemory(t) : temp_recomp::SurfaceMemoryView{};
    const bool published = temp_recomp::WithLivePhysicalBacking(t.mirror_lifetime, t.data,
        memory.bytes.data(), memory.bytes.size(), [&] {
        // Validate the current destination after waiting for the GPU. A refused
        // publication must leave the previous CPU-overlay snapshot intact.
        if (t.native_memory && !temp_recomp::ValidSurfaceRows(memory, t.gw, t.gh)) return false;
        const bool packed = t.native_memory && !ext_
            ? surface_snapshots_.Pack(t.read, t.gw, t.gh, mapped.bytes, mapped.pitch)
            : temp_recomp::PackSurfaceRows(t.read, t.gw, t.gh, mapped.bytes, mapped.pitch);
        if (!packed)
            throw std::runtime_error("Native target readback footprint differs");
        const uint32_t row = t.gw * 4;
        if (t.native_memory) {
            temp_recomp::PublishSurfaceRows(memory.bytes.data(), memory.pitch, t.read.data(), row, row, t.gh);
            ++g_surface_memory_perf.writes;
        } else {
            auto* guest = guest_memory_.Map(data);
            temp_recomp::PublishSurfaceRows(guest, GuestPitch(t.gw), t.read.data(), row, row, t.gh);
        }
        t.drawn = false;
        t.scanout_seed_pending = false;
        t.sig = TargetSignature(t, guest_memory_);
        return true;
    });
    if (!published) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        observe(5, &t, memory);
#endif
        if (exact && t.mirror_lifetime) throw std::logic_error("Aliased color backing became unavailable");
        return;
    }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    observe(0, &t, memory, t.read);
#endif
}

// A NOOVERWRITE lock: the console reads whatever the GPU has finished, so a surface locked every frame gets the newest
// finished copy (a frame or two old) and the CPU never waits on the GPU; one locked now and then still waits in Sync
void D3D12Backend::SyncLate(uint32_t data, uint32_t size) {
    device_work_dirty_=true;
    if (!DeliverLate(data, size)) Sync(data, size);
    RecordLate(data);
}

#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
void D3D12Backend::ObserveLateInput(uint32_t kind,uint32_t reason,uint32_t identity,uint32_t requested,const Late*l,temp_recomp::SurfaceMemoryView memory,uint64_t done,uint64_t now,int slot,uint64_t before,uint64_t after,std::span<const uint8_t>mapped,uint32_t source_pitch)noexcept{
    try{if(!late_input_checked_){late_input_checked_=true;if(const char*path=std::getenv("TEMP_RECOMP_LATE_INPUT_DIR");path&&*path)late_input_=std::make_unique<temp_recomp::LateReadbackInputTrace>(std::filesystem::path(path));}if(!late_input_)return;
        if(memory.bytes.size()>temp_recomp::LateReadbackInputTrace::MaxBytes){late_input_->Finish(2);return;}
        temp_recomp::LateReadbackInput v;const auto stamp=input_clock_?input_clock_->value.load(std::memory_order_acquire):0;v.source_session=uint32_t(stamp>>32);v.source_sequence=uint32_t(stamp)&~temp_recomp::ConsumerInputClock::ExecutingCompletion;v.source_phase=bool(uint32_t(stamp)&temp_recomp::ConsumerInputClock::ExecutingCompletion);
        if(kind==1||kind==3){if(auto*op=temp_recomp::consumer_operation_scope;op&&op->sink&&(kind==3||op->opcode==8)&&op->sequence){v.source_session=op->sink->SessionIdentity();v.source_sequence=op->sequence;v.source_phase=op->opcode==13?1u:0u;last_late_session_=v.source_session;last_late_sequence_=v.source_sequence;}}
        else if(v.source_session&&v.source_session==last_late_session_)v.source_sequence=std::max(v.source_sequence,last_late_sequence_);
        v.kind=kind;v.identity=identity;v.requested=requested;v.reason=reason;v.flags=uint32_t(native_surface_memory_)|(l&&l->captured_memory.data?2u:0u);v.slot=slot<0?UINT32_MAX:uint32_t(slot);v.done=done;v.now=now;v.before=before;v.after=after;v.pitch=memory.pitch;v.capacity=uint32_t(memory.bytes.size());if(l){v.generation=l->input_generation;v.width=l->gw;v.height=l->gh;v.row_pitch=l->row_pitch;v.next=l->next;std::copy_n(l->fence,3,v.fences.begin());std::copy_n(l->frame,3,v.frames.begin());}late_input_->Observe(v,mapped,source_pitch);
    }catch(...){if(late_input_)late_input_->Finish(2);}
}
#endif
bool D3D12Backend::DeliverLate(uint32_t data, uint32_t size) {
    std::lock_guard lock(late_lock_);
    auto it = late_.find(data);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (it == late_.end()){ObserveLateInput(2,2,data,size,nullptr,{},0,0,-1,0,0);return false;}
#else
    if (it == late_.end()) return false;
#endif
    Late& l = it->second;
    if (IsPackedColorBacking(l.captured_memory)) return false;
    if (l.mirror_lifetime && l.mirror_lifetime->Released()) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        ObserveLateInput(2,3,data,size,&l,{},0,0,-1,l.delivered,l.delivered);
#endif
        return false;
    }
    // copies of an older, larger target at this address: Sync then reads the surface's current target, if it fits
    temp_recomp::SurfaceMemoryView memory;
    if(native_surface_memory_){
        if(l.captured_memory.data)memory={{l.captured_memory.data,l.captured_memory.bytes},l.captured_memory.pitch};
        else if(surface_memory_source_)memory=surface_memory_source_->Capture(data,l.gw,l.gh,false);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(!NativeSurfaceReadBackFits(memory,data,l.gw,l.gh,size)){ObserveLateInput(2,3,data,size,&l,memory,0,0,-1,l.delivered,l.delivered);return false;}
#else
        if(!NativeSurfaceReadBackFits(memory,data,l.gw,l.gh,size))return false;
#endif
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    }else if (!ReadBackFits(data, l.gw, l.gh, size)){ObserveLateInput(2,3,data,size,&l,{},0,0,-1,l.delivered,l.delivered);return false;}
#else
    }else if (!ReadBackFits(data, l.gw, l.gh, size)) return false;
#endif
    const uint64_t done = fence_->GetCompletedValue();
    if (done == UINT64_MAX) throw std::runtime_error("Native late readback: GPU removed");
    const uint64_t now = presents_seen_.load();
    const int best = temp_recomp::NewestLateReadbackSlot<kFrames>(l.fence, l.frame, done, now);
    if (best < 0) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        ObserveLateInput(2,4,data,size,&l,memory,done,now,best,l.delivered,l.delivered);
#endif
        if (diag::Perf()) {
            LOG_FIRST(16, "perf: late %08X nothing finished: done %llu now %llu, slots %llu/%llu %llu/%llu %llu/%llu",
                      data, (unsigned long long)done, (unsigned long long)now, (unsigned long long)l.fence[0],
                      (unsigned long long)l.frame[0], (unsigned long long)l.fence[1], (unsigned long long)l.frame[1],
                      (unsigned long long)l.fence[2], (unsigned long long)l.frame[2]);
        }
        return false;
    }
    if (l.fence[best] > l.delivered) {
        uint8_t* p = nullptr;
        // the last row is not padded to the pitch: a range to the end of the pitch fails to map
        D3D12_RANGE rr{0, size_t(l.row_pitch) * (l.gh - 1) + l.gw * 4};
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if (FAILED(l.rb[best]->Map(0, &rr, reinterpret_cast<void**>(&p)))){ObserveLateInput(2,5,data,size,&l,memory,done,now,best,l.delivered,l.delivered);return false;}
#else
        if (FAILED(l.rb[best]->Map(0, &rr, reinterpret_cast<void**>(&p)))) return false;
#endif
        bool stored=true;
        if(native_surface_memory_){
            stored = temp_recomp::WithLivePhysicalBacking(l.mirror_lifetime, data,
                memory.bytes.data(), memory.bytes.size(), [&] {
                return temp_recomp::StoreSurfaceRows(memory, l.gw, l.gh, {p, rr.End}, l.row_pitch);
            });
            if(stored)++g_surface_memory_perf.writes;
        }else{
            uint32_t pitch = GuestPitch(l.gw);
            uint8_t* dst = guest_memory_.Map(data);
            temp_recomp::PublishSurfaceRows(dst, pitch, p, l.row_pitch, l.gw * 4, l.gh);
        }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        ObserveLateInput(2,stored?0u:6u,data,size,&l,memory,done,now,best,l.delivered,stored?l.fence[best]:l.delivered,stored?std::span<const uint8_t>(p,rr.End):std::span<const uint8_t>{},l.row_pitch);
#endif
        D3D12_RANGE none{0, 0};
        l.rb[best]->Unmap(0, &none);
        if(!stored)return false;
        l.delivered = l.fence[best];
    }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    else ObserveLateInput(2,1,data,size,&l,memory,done,now,best,l.delivered,l.delivered);
#endif
    return true;
}

// a slot set for another size: its buffers go with the frame
void D3D12Backend::ResetLate(Late& l, const Target& t) {
    const bool same_shape = !ext_ && !t.depth && t.native_memory && l.gw == t.gw && l.gh == t.gh &&
        CanTrimLateReadbackStorage();
    unsigned reusable = kFrames;
    bool projection = false;
    if (same_shape) {
        const auto completed = fence_->GetCompletedValue();
        if (completed != UINT64_MAX) {
            // Only finished buffers can become immediately writable scratch.
            // Keep their original trim deadline until the next copy records.
            if (l.readback_release_at) {
                for (unsigned i = 0; i < kFrames; ++i) {
                    if (!l.rb[i] || l.fence[i] > completed) continue;
                    reusable = i;
                    break;
                }
            }
            // The projection is scratch in COPY_SOURCE. Queue order protects
            // earlier copies even when the texture also serves the next one.
            projection = reusable != kFrames && l.down_state == D3D12_RESOURCE_STATE_COPY_SOURCE;
        }
    }
    auto& garbage = CurrentFrame().garbage;
    for (unsigned i = 0; i < kFrames; ++i) {
        if (i != reusable && l.rb[i]) garbage.push_back(l.rb[i]);
    }
    if (l.down) garbage.push_back(l.down);

    // Publish the new ring only after the fallible retention calls. A reusable
    // allocation carries no old fence, destination, or delivered snapshot.
    Late fresh;
    if (reusable != kFrames) {
        fresh.rb[0] = std::move(l.rb[reusable]);
        fresh.readback_release_at = l.readback_release_at;
    }
    if (projection) fresh.down = std::move(l.down);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    fresh.input_generation = t.input_backing_generation ? t.input_backing_generation : ++late_input_generation_;
#endif
    fresh.gw = t.gw;
    fresh.gh = t.gh;
    l = std::move(fresh);
}

// Caller holds late_lock_. Projection textures are separate from the target
// and are left in COPY_SOURCE after every projection.
ShrinkOptions D3D12Backend::FindLateProjection(const Target& target) const noexcept {
    for (const auto& [_, peer] : late_) {
        if (peer.down && peer.gw == target.gw && peer.gh == target.gh &&
            peer.down.Get() != target.res.Get())
            return {.into = peer.down.Get(), .into_state = peer.down_state};
    }
    return {};
}

ComPtr<ID3D12Resource> D3D12Backend::TryShareLateProjection(const Target& target) {
    if (ext_ || !CanTrimLateReadbackStorage()) return {};
    // DeliverLate can hold the lock while it copies an older staging buffer.
    std::unique_lock lock(late_lock_, std::try_to_lock);
    if (!lock) return {};
    const auto projection = FindLateProjection(target);
    if (projection.into_state != D3D12_RESOURCE_STATE_COPY_SOURCE) return {};
    return ComPtr<ID3D12Resource>{projection.into};
}

// the target as a guest sized BGRA copy source, shrunk into l.down when it is not one already
ID3D12Resource* D3D12Backend::PrepareLateSource(Target& t, Late& l) {
    ShrinkOptions reuse{.into = l.down.Get(), .into_state = l.down_state};
    if (!reuse.into && !ext_ && NeedsGuestColorProjection(t, t.native_memory && t.dx != 0)) {
        // RecordLate holds late_lock_ through the copy into the readback slot.
        // The native queue orders each projection before that copy. Shrink
        // leaves the scratch in COPY_SOURCE, so the next surface can use it
        // even while its earlier contents are still in flight.
        reuse = FindLateProjection(t);
    }
    CopySource src = PrepareCopySource(t, reuse);
    if (src.down) {
        l.down = src.down;
        l.down_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
    }
    return src.res;
}

// src into the readback buffer of the slot, made on first use
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
void D3D12Backend::RecordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src,uint32_t todo_identity) {
#else
void D3D12Backend::RecordLateCopy(Late& l, uint32_t slot, ID3D12Resource* src) {
#endif
    const auto transfer = temp_recomp::D3D12TextureTransfer::Query(*dev_.Get(), src->GetDesc(), 0);
    if (!transfer) return;
    const bool trim_storage = CanTrimLateReadbackStorage();
    auto& readback = l.rb[slot];
    if (trim_storage && !readback)
        readback = temp_recomp::TakeCompatibleReadback(spare_late_readback_, transfer.bytes);
    if (!readback && FAILED(transfer.CreateReadback(*dev_.Get(), readback))) return;
    transfer.RecordReadback(*List(), src, 0, readback.Get());
    l.row_pitch = transfer.placed.Footprint.RowPitch;
    l.fence[slot] = fence_.Submitted() + 1;  // the next Submit carries it
    l.frame[slot] = presents_;
    if (trim_storage) {
        l.readback_release_at = presents_ + kStaleFrames + 1;
        if (!next_readback_trim_) next_readback_trim_ = l.readback_release_at;
    }
    l.next = (slot + 1) % kFrames;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    const auto memory=l.captured_memory.data?temp_recomp::SurfaceMemoryView{{l.captured_memory.data,l.captured_memory.bytes},l.captured_memory.pitch}:temp_recomp::SurfaceMemoryView{};
    ObserveLateInput(1,0,todo_identity,0,&l,memory,0,presents_,int(slot),l.delivered,l.delivered);
#endif
}

bool D3D12Backend::CanTrimLateReadbackStorage() const {
    if (!SupportsHostSurfaceTargets() || native_recording_ || cap_) return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if (temp_recomp::ObservingConsumerInput()) return false;
#endif
    return true;
}

void D3D12Backend::TrimColdLateReadbackStorage(uint64_t presented) {
    if (!next_readback_trim_ || presented < next_readback_trim_ || !CanTrimLateReadbackStorage()) return;
    ComPtr<ID3D12Resource> retired;
    ComPtr<ID3D12Resource> unused_projection;
    {
        std::unique_lock lock(late_lock_, std::try_to_lock);
        if (!lock) return;
        const auto completed = fence_->GetCompletedValue();
        if (completed == UINT64_MAX) return;
        next_readback_trim_ = 0;
        for (auto& [_, late] : late_) {
            if (!late.readback_release_at) continue;
            if (!retired && late.readback_release_at <= presented &&
                temp_recomp::CanRetireLateReadbackSlots<kFrames>(late.fence, late.frame, completed, presented)) {
                for (unsigned slot = 0; slot < kFrames; ++slot) {
                    if (!late.rb[slot]) continue;
                    retired = std::move(late.rb[slot]);
                    late.fence[slot] = 0;
                    late.frame[slot] = 0;
                    break;
                }
                if (std::ranges::none_of(late.rb, [](const auto& buffer) { return bool(buffer); })) {
                    // A compatible rebind carries scratch but no recorded copy
                    // layout. Drop that unused projection on the old deadline.
                    if (!late.row_pitch) unused_projection = std::move(late.down);
                    late.readback_release_at = 0;
                    continue;
                }
            }
            // Keep the existing ring ready for active reads. Free at most one
            // expired allocation per presentation, without waiting on the GPU.
            const auto next = std::max(presented + 1, late.readback_release_at);
            if (!next_readback_trim_ || next < next_readback_trim_) next_readback_trim_ = next;
        }
    }
    if (retired) spare_late_readback_ = std::move(retired);
}

void D3D12Backend::TrimDiscardedSnapshots() {
    if (!next_snapshot_trim_ || frame_ < next_snapshot_trim_) return;
    std::vector<uint8_t> retired;
    {
        std::unique_lock lock(late_lock_, std::try_to_lock);
        if (!lock) return;
        next_snapshot_trim_ = 0;
        for (auto& [data, late] : late_) {
            if (!late.snapshot_release_at) continue;
            const auto target = targets_.find(TargetMapKey(data, false));
            if (target == targets_.end() || !target->second.read.empty() || !target->second.read.capacity()) {
                late.snapshot_release_at = 0;
                continue;
            }
            if (!retired.capacity() && late.snapshot_release_at <= frame_) {
                retired.swap(target->second.read);
                late.snapshot_release_at = 0;
                continue;
            }
            // Release at most one allocation per presented frame.
            const auto next = std::max(frame_ + 1, late.snapshot_release_at);
            if (!next_snapshot_trim_ || next < next_snapshot_trim_) next_snapshot_trim_ = next;
        }
    }
    // Returning memory can take time. Leave the title's readback lock free.
    surface_snapshots_.Discard(retired);
}

void D3D12Backend::RecordLate(uint32_t data) {
    device_work_dirty_=true;
    auto it = targets_.find(TargetMapKey(data, false));
    if (it == targets_.end() || TargetStale(data)) return;
    Target& t = it->second;
    PerfScope perf_sync{g_perf.sync};
    g_perf.lates++;
    // What DeliverLate or Sync left in guest memory is no CPU write to upload back.
    uint64_t signature = 0;
    if (!temp_recomp::WithLivePhysicalBacking(t.mirror_lifetime, t.data,
            t.captured_memory.data, t.captured_memory.bytes, [&] {
                signature = TargetSignature(t, guest_memory_);
                return true;
            })) return;
    std::lock_guard lock(late_lock_);
    const uint64_t completed = fence_->GetCompletedValue();
    if (completed == UINT64_MAX) throw std::runtime_error("Native late readback: GPU removed");
    t.sig = signature;
    const bool discarded = t.native_memory && !ext_ && !t.read.empty();
    t.read.clear();
    Late& l = late_[data];
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    const auto previous_generation=l.input_generation;const auto previous_delivered=l.delivered;const bool input_reset=l.gw!=t.gw||l.gh!=t.gh;
#endif
    if (l.gw != t.gw || l.gh != t.gh) {
        if (diag::Perf()) LOG_FIRST(16, "perf: late %08X ring reset, %ux%u -> %ux%u", data, l.gw, l.gh, t.gw, t.gh);
        ResetLate(l, t);
    }
    if (discarded) {
        l.snapshot_release_at = frame_ + kStaleFrames + 1;
        if (!next_snapshot_trim_) next_snapshot_trim_ = l.snapshot_release_at;
    }
    // A captured backing remains valid through this target's readback lifetime.
    // Explicit dynamic native providers retain their own registry contract.
    l.captured_memory=t.captured_memory;
    l.mirror_lifetime=t.mirror_lifetime;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(input_reset){const auto memory=l.captured_memory.data?temp_recomp::SurfaceMemoryView{{l.captured_memory.data,l.captured_memory.bytes},l.captured_memory.pitch}:temp_recomp::SurfaceMemoryView{};ObserveLateInput(3,previous_generation,data,0,&l,memory,0,presents_,-1,previous_delivered,0);}
#endif
    // Snapshots on this command list become visible at the same fence.
    // Legacy D3D12 copies to the same buffer finish in recording order, so
    // reuse the latest pending slot and keep older completed snapshots intact.
    // Extensions can submit while resolving the source and keep their ring path.
    const uint32_t latest = (l.next + kFrames - 1) % kFrames;
    const bool reuse = !ext_ && l.fence[latest] > completed && l.fence[latest] == fence_.Submitted() + 1;
    const uint32_t slot = reuse ? latest : l.next;
    if (!reuse && l.fence[slot] > completed) return;
    ID3D12Resource* src = PrepareLateSource(t, l);
    if (!src) return;
    if (!ext_) temp_recomp::ReuseDeliveredLateReadbackBuffer(l.rb, l.fence, slot, completed, l.delivered);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    RecordLateCopy(l, slot, src,data);
#else
    RecordLateCopy(l, slot, src);
#endif
}

// filters src into a new w x h target, left as a copy source
ComPtr<ID3D12Resource> D3D12Backend::Shrink(ID3D12Resource* src, D3D12_RESOURCE_STATES& st, DXGI_FORMAT fmt,
                                            uint32_t w, uint32_t h, const ShrinkOptions& o) {
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC td = Texture2DDesc(DXGI_FORMAT_B8G8R8A8_UNORM, w, h);
    td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE cv{};
    cv.Format = td.Format;
    ComPtr<ID3D12Resource> down = o.into;
    D3D12_RESOURCE_STATES down_state = o.into ? o.into_state : D3D12_RESOURCE_STATE_RENDER_TARGET;
    g_perf.shrinks++;
    if (!target_views_.HasRoom(false)) return nullptr;
    if (!down && FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                                                    D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, IID_PPV_ARGS(&down)))) {
        return nullptr;
    }
    const float uv[4] = {o.u_offset, 0, o.u_scale, 1};
    const auto blit = PrepareBlit(uv, {.alpha = true, .taps = o.taps, .mul = o.mul});
    if (!blit.pipeline) throw std::runtime_error("Could not prepare readback projection pipeline");
    // Complete fallible setup before changing the shared projection's state.
    if (o.into) Transition(down.Get(), down_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    // A new projection may already be recorded when readback setup fails.
    // A reused late projection retains its existing ring owner.
    if (!o.into) CurrentFrame().garbage.push_back(down);
    // borrows the next free view without taking it, only for this recording
    D3D12_CPU_DESCRIPTOR_HANDLE rh = target_views_.BorrowColor();
    dev_->CreateRenderTargetView(down.Get(), nullptr, rh);
    Transition(src, st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    SetBlitTarget(rh, w, h);
    RecordBlit(src, fmt, blit);
    Transition(down.Get(), down_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    return down;
}

// Map the BGRA copy source after its GPU work completes.
HRESULT D3D12Backend::ReadBack(ID3D12Resource* res, ReadbackMapping& out, bool borrow_spare) {
    const auto transfer = temp_recomp::D3D12TextureTransfer::Query(*dev_.Get(), res->GetDesc(), 0);
    if (!transfer) return E_INVALIDARG;
    auto* spare = borrow_spare && spare_late_readback_ && CanTrimLateReadbackStorage()
        ? std::addressof(spare_late_readback_) : nullptr;
    auto rb = spare ? temp_recomp::TakeCompatibleReadback(*spare, transfer.bytes) : temp_recomp::D3D12ReadbackBuffer{};
    if (!rb) {
        spare = nullptr;
        const auto result = transfer.CreateReadback(*dev_.Get(), rb);
        if (FAILED(result)) {
            LOGE("Native target readback allocation failed: HRESULT %08lX", static_cast<unsigned long>(result));
            return result;
        }
    }
    auto& commands = *List();
    // The submitted copy can still be pending if its signal or wait fails.
    CurrentFrame().garbage.push_back(rb);
    transfer.RecordReadback(commands, res, 0, rb.Get());
    Submit(true, cap_ ? GpuWaitReason::Capture : GpuWaitReason::Readback);
    const auto result = out.MapCompleted(std::move(rb), transfer.bytes, transfer.placed.Footprint.RowPitch, spare);
    if (FAILED(result))
        LOGE("Native target readback mapping failed: HRESULT %08lX", static_cast<unsigned long>(result));
    return result;
}

// BMP file and info header: byte offsets of the fields CapSave writes
constexpr int kBmpHeaderBytes = 54;
constexpr int kBmpFileSize = 2;
constexpr int kBmpPixelOffset = 10;
constexpr int kBmpInfoSize = 14;
constexpr int kBmpWidth = 18;
constexpr int kBmpHeight = 22;  // negative: rows top down
constexpr int kBmpPlanes = 26;
constexpr int kBmpBitCount = 28;
constexpr int kBmpImageSize = 34;
constexpr uint32_t kBmpInfoBytes = 40;

void D3D12Backend::CapSave(const CapImage& img, const char* name) {
    ComPtr<ID3D12Resource> down = Shrink(img.res, *img.state, img.fmt, img.w, img.h, {.mul = img.mul});
    std::vector<uint8_t> px;
    {
        ReadbackMapping mapped;
        if (!down || FAILED(ReadBack(down.Get(), mapped)) ||
            !temp_recomp::PackSurfaceRows(px, img.w, img.h, mapped.bytes, mapped.pitch)) return;
    }
    FILE* f = _wfopen((cap_dir_ / (std::string(name) + ".bmp")).c_str(), L"wb");
    if (!f) return;
    uint8_t hd[kBmpHeaderBytes] = {'B', 'M'};  // BITMAPFILEHEADER and BITMAPINFOHEADER, top down 32 bit
    auto put = [&](int o, uint32_t v) { std::memcpy(hd + o, &v, 4); };
    put(kBmpFileSize, kBmpHeaderBytes + uint32_t(px.size()));
    put(kBmpPixelOffset, kBmpHeaderBytes);
    put(kBmpInfoSize, kBmpInfoBytes);
    put(kBmpWidth, img.w);
    put(kBmpHeight, uint32_t(-int32_t(img.h)));
    hd[kBmpPlanes] = 1;
    hd[kBmpBitCount] = 32;
    put(kBmpImageSize, uint32_t(px.size()));
    fwrite(hd, 1, kBmpHeaderBytes, f);
    fwrite(px.data(), 1, px.size(), f);
    fclose(f);
}

void D3D12Backend::CapSave(Target& t, const char* name) {
    DXGI_FORMAT fmt = t.depth ? DepthSample(t.depth_storage) : t.fmt;
    float mul = t.depth ? 1 : t.range;
    CapSave({.res = t.res.Get(), .state = &t.state, .fmt = fmt, .w = t.gw, .h = t.gh, .mul = mul}, name);
}

// the frame moves to another target: save the one it leaves
void D3D12Backend::CapStep(const Surface& rt) {
    uint32_t d = SurfaceBound(rt) ? ReadSurfaceIdentity(rt) : 0;
    if (d == cap_rt_) return;
    auto it = targets_.find(TargetMapKey(cap_rt_, false));
    if (cap_rt_ && it != targets_.end()) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_%08X", cap_i_, cap_rt_);
        CapSave(it->second, name);
    }
    auto z = targets_.find(TargetMapKey(cap_rt_, true));
    if (cap_rt_ && z != targets_.end()) {
        char name[32];
        snprintf(name, sizeof(name), "%04u_%08X_z", cap_i_, cap_rt_);
        CapSave(z->second, name);
    }
    cap_rt_ = d;
}

void D3D12Backend::Capture(Target& t, const char* tag, float mul) {
    if (!cap_) return;
    char name[32];
    snprintf(name, sizeof(name), "%04u_%s_%08X", cap_i_, tag, t.data);
    CapSave({.res = t.res.Get(), .state = &t.state, .fmt = t.fmt, .w = t.gw, .h = t.gh, .mul = mul}, name);
}

void D3D12Backend::SetGamma(const uint8_t* ramp) {SetGammaValues(ramp,true);}
void D3D12Backend::SetSourceGamma(const uint8_t* ramp) {SetGammaValues(ramp,false);}
void D3D12Backend::SetGammaValues(const uint8_t* ramp,bool overlay_policy) {
    device_work_dirty_ = true;
    const auto update = gamma_ramp_.Set(ramp, overlay_policy);
    if (update.replaced_overlay_black)
        LOG_FIRST(4, "d3d12: all black gamma ramp ignored, the title blanks it for the overlay");
    if (update.changed) {
        static int last_mean = -1, last_max = -1;
        const auto stats = gamma_ramp_.RampStatistics();
        if (stats.mean != last_mean || stats.maximum != last_max) {
            last_mean = stats.mean;
            last_max = stats.maximum;
            LOGI("d3d12: gamma ramp mean=%d max=%d (after all-black handling)", last_mean, last_max);
        }
    }
}

#include "d3d12_target_snapshot.inc"
#include "d3d12_depth_pack.inc"
#include "d3d12_native_recording.inc"
}  // namespace
std::unique_ptr<Backend> CreateD3D12Backend(
    D3D12BackendServices services,
    std::unique_ptr<SamplerSource> sampler_source, std::unique_ptr<PipelineSource> pipeline_source,
    std::unique_ptr<SurfaceMemorySource> surface_memory, std::unique_ptr<SurfaceUploadSource> surface_upload,
    std::unique_ptr<SurfaceCopySource> surface_copy, std::unique_ptr<FragmentSource> fragment_source,
    std::unique_ptr<FixedVertexSource> fixed_vertex_source, std::unique_ptr<PixelSource> pixel_source) {
    return std::make_unique<D3D12Backend>(services, std::move(sampler_source), std::move(pipeline_source),
        std::move(surface_memory), std::move(surface_upload), std::move(surface_copy),
        std::move(fragment_source), std::move(fixed_vertex_source), std::move(pixel_source), bool(g_extension));
}

}  // namespace gpu
