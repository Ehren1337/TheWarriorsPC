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
// Carried forward from the projectâ€™s bundled runtime/gpu/backend.h.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>

#include "native_graphics_state.h"
#include "recorded_state_snapshot.h"
#include "native_sampler.h"
#include "native_surface_memory.h"
#include "native_surface_upload.h"
#include "native_surface_copy_types.h"
#include "native_completion.h"
#include "native_device_progress.h"
#include "native_visibility_report.h"
#include "native_visibility_delivery.h"
#include "native_memory_region.h"
#include "retained_render_target.h"
#include "packed_depth_readback.h"
#include <vector>

#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "../runtime/core/callback_capture_scope.h"
namespace temp_recomp {struct ConsumerInputClock;}
#endif
namespace temp_recomp {class GeometryUpload;class GeometryRecord;class TargetSnapshot;struct TargetSnapshotDescription;}
namespace temp_recomp {class GeometryStorageLayout;class OrderedGeometryReservation;struct OrderedGeometryDispatch;}
namespace temp_recomp {struct IndexedPackerBindingRecipe;struct IndexedPackerGpuInput;}
namespace gpu {

struct VertexBuffer;
struct Assembled;
struct FixedVertexControls;
struct PixelKey;
struct TexInfo;
class PixelSource {
public:
    virtual ~PixelSource()=default;
    virtual PixelKey Capture(const State&,const TexInfo*)=0;
};

// Optional source API decoder; called with the consumer snapshot,never live state.
class FixedVertexSource {
public:
    virtual ~FixedVertexSource() = default;
    virtual const FixedVertexControls& Capture(const State&) = 0;
};

// D3DCLEAR flags as the XDK defines them
enum : uint32_t {
    kClearTarget = 0xF0,  // ARGB channels
    kClearZ = 0x01,
    kClearStencil = 0x02,
};

using StateChanges = std::array<uint64_t, State::kDirtyWords>;
using SamplerArray = std::array<SamplerState,4>;

// Optional frontend adapter. It receives the consumer's captured state, never
// a live producer pointer. A null change mask means a synchronous full check.
class SamplerSource {
public:
    virtual ~SamplerSource() = default;
    virtual void Capture(const State&, const StateChanges*, SamplerArray&) = 0;
};

// Optional source boundary; returned native state is source-owned and consumed
// before the next Capture. Never retain a pointer to the supplied State.
class PipelineSource {
public:
    virtual ~PipelineSource() = default;
    virtual const PipelineState& Capture(const State&) = 0;
    virtual PipelineDynamicState Dynamic(const State&) = 0;
};

// Optional source boundary. Capture only the immutable consumer snapshot.
class FragmentSource {
public:
    virtual ~FragmentSource() = default;
    virtual const FragmentState& Capture(const State&) = 0;
};

inline void ValidateNativeDrawPrograms(const State& state) {
    if(state.ps&&!HasNativePixelCombiner(state))
        throw std::invalid_argument("Native renderer requires a native pixel program;source fallback is unavailable");
    if(UsesProgrammableVertexShader(state)&&!HasNativeVertexProgram(state))
        throw std::invalid_argument("Native renderer requires a native vertex program;source fallback is unavailable");
    if(UsesVertexLayout(state)&&!HasNativeVertexLayout(state))
        throw std::invalid_argument("Native renderer requires a native vertex layout;source fallback is unavailable");
}

inline void ValidateNativeVertexBinding(const State& state) {
    ValidateNativeDrawPrograms(state);
    if(!HasNativeVertexLayout(state))
        throw std::invalid_argument("Native draw requires a captured vertex layout;source fallback is unavailable");
}

// Native resource descriptions are prepared before any queue mutation. Missing
// source support is an error, never permission to serialize a legacy header.
struct CapturedNativeResources {
    std::array<ImageView,4> images;
    std::array<PaletteView,4> palettes;
};
inline CapturedNativeResources CaptureNativeResources(const State& s,ImageSource* images,PaletteSource* palettes,
                                                     bool image_support,bool palette_support,uint8_t sampled=15) {
    if(sampled&~15u)throw std::invalid_argument("Invalid native sampled image stage mask");
    CapturedNativeResources out{s.images,s.palette_views};
    for(size_t i=0;i<4;++i) {
        auto& image=out.images[i];auto& palette=out.palettes[i];
        // Source bindings stay intact. Only required immutable inputs enter
        // this draw;later activation captures the then-current bytes again.
        if(!(sampled>>i&1)){image={};palette={};continue;}
        if(!ImageBound(image)) {
            image={};
            if(s.textures[i]) {
                if(!images||!image_support)throw std::logic_error("Native image capture is unavailable");
                image=images->Capture(s.textures[i]);
                if(!ImageBound(image))throw std::invalid_argument("Native texture capture failed;source fallback is unavailable");
            }
        }
        if(ImageBound(image)&&(!image_support||!ValidImage(image)))
            throw std::invalid_argument("Invalid required native image");
        if(!palette.colours) {
            palette={};
            if(s.palettes[i]&&(!palettes||!palette_support||!palettes->CaptureRequired(s.palettes[i],palette)))
                throw std::invalid_argument("Native palette capture failed;source fallback is unavailable");
        }
        if(palette.colours&&(!palette_support||!palette.count||palette.count>256))
            throw std::invalid_argument("Invalid required native palette");
    }
    return out;
}
inline void ValidateNativeResources(const State& s) {
    for(size_t i=0;i<4;++i) {
        if(s.textures[i]||s.palettes[i])
            throw std::invalid_argument("Native draw requires captured images/palettes;source headers are unavailable");
        if(ImageBound(s.images[i])&&!ValidImage(s.images[i]))throw std::invalid_argument("Invalid native image");
        if(s.palette_views[i].colours&&(!s.palette_views[i].count||s.palette_views[i].count>256))
            throw std::invalid_argument("Invalid native palette");
    }
}

inline void ValidateNativeStreams(const State& state,bool host0=false) {
    for(size_t i=host0?1:0;i<state.streams.size();++i){const auto& stream=state.streams[i];
        if(!stream.data&&(stream.vb||stream.window))throw std::invalid_argument("Native draw requires a captured vertex stream");
        if(stream.window&&!stream.window->Contains(stream.data))throw std::invalid_argument("Invalid native stream address window");
    }
}
inline std::array<State::Stream,16> CaptureNativeStreams(const State& state,VertexStreamSource* source,bool support,bool host0=false){
    auto streams=state.streams;
    for(size_t i=0;i<streams.size();++i){auto& stream=streams[i];
        if(host0&&i==0){stream.vb=0;stream.data=nullptr;stream.window=nullptr;continue;}
        if(stream.data){if(!support)throw std::logic_error("Native streams unsupported");stream.vb=0;}
        else if(stream.vb){
            if(!source||!support)throw std::logic_error("Native stream capture unavailable");
            stream=source->Capture(stream.vb,stream.stride);
            if(!stream.data||stream.vb)throw std::invalid_argument("Native stream capture failed;source fallback is unavailable");
        }
        if(stream.window&&!stream.window->Contains(stream.data))throw std::invalid_argument("Invalid captured native stream window");
    }
    return streams;
}

inline void ValidateNativeSurface(const Surface&s,bool supported,bool depth=false){
    if(s.header)throw std::invalid_argument("Native surface requires captured descriptions;source headers are unavailable");
    if (s.storage.depth_format != SurfaceDepthFormat::Fixed && (!depth || !SurfaceDescribed(s.native)))
        throw std::invalid_argument("Floating-depth format on a color surface");
    if(SurfaceDescribed(s.native)&&(!supported||!ValidSurfaceDescription(s.native)))throw std::invalid_argument("Invalid native surface target");
    if(!ValidSurfaceStorage(s.storage)||((SurfaceStorageBound(s.storage)||SurfaceMirrorBound(s.storage))&&!SurfaceDescribed(s.native)))throw std::invalid_argument("Invalid native surface storage");
    if(SurfaceMirrorBound(s.storage))CaptureSurfaceCpuBacking(s.storage,s.native.width,s.native.height,depth);
}

struct RetainedTargetBinding {
    Surface surface;
    uint64_t allocation = 0;
    bool depth = false;
    std::shared_ptr<const std::vector<uint8_t>> guest_depth;
};
using RetainedRenderTargetPtr = std::unique_ptr<temp_recomp::RetainedRenderTarget>;

struct RenderTargetNotResident : std::invalid_argument {
    RenderTargetNotResident() : std::invalid_argument("Exact target export found no GPU target") {}
};

class Backend {
public:
    virtual ~Backend() = default;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    virtual void SetConsumerInputClock(std::shared_ptr<temp_recomp::ConsumerInputClock>){}
    virtual std::unique_ptr<temp_recomp::CallbackCaptureScope> BeginSynchronousCallbackCapture(uint32_t,uint32_t,uint32_t)noexcept{return {};}
#endif
    // Return true only when this consumer wants captured-state notifications.
    virtual bool RecordedStateMode(bool) { return false; }
    // Only explicit source/reference consumers require rs/tss table snapshots.
    virtual bool UsesSourceStateTables() const { return true; }
    virtual void StateCaptured(const State&, const StateChanges&) {}
    // the title's back buffer size, the output window may differ
    virtual bool Init(uint32_t width, uint32_t height) = 0;
    // rects: count D3DRECTs (4 x int32), null for the whole viewport
    virtual void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
                       uint32_t stencil) = 0;
    // indices: the title's 16 bit indices, null for non indexed draws, then start is the first vertex
    virtual void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) = 0;
    // Draw accepts borrowed native bases in State::streams. They must stay
    // readable/unmodified through CPU consumption (Fence/WaitFence on the
    // threaded backend), unlike the copied/consumed-before-return UP contract.
    // A synchronous implementation consumes source bytes before Draw returns.
    virtual bool SupportsHostSurfaceTargets() const { return false; }
    // Optional CPU-only hint. Consume metadata before return; any background
    // work owns its source. Safe from the producer thread; no GPU commands.
    virtual void PrepareVertexShader(const VertexShader&) {}
    // Drain only CPU compilation; safe before process exit, no GPU flush.
    virtual void StopShaderPreparation() {}
    virtual bool SupportsHostVertexPrograms() const { return false; }
    virtual bool SupportsHostPixelCombiners() const { return false; }
    virtual bool SupportsHostFixedPixels() const { return false; }
    virtual bool SupportsHostVertexLayouts() const { return false; }
    virtual bool SupportsHostImages() const { return false; }
    // Pure producer-thread query;unknown/extended consumers retain all stages.
    virtual uint8_t SampledImageStages(const State&)const{return 15;}
    virtual bool SupportsHostPalettes() const { return false; }
    virtual bool SupportsHostStreams() const { return false; }
    // Native unindexed stream-zero input. Source bytes are consumed or copied
    // before return; callers may immediately reuse them. Other streams retain
    // their existing resource/fence contract. No Xbox buffer header is needed.
    // Owned native assembly output;shader_count preserves shader classification
    // of the recorded call. Texture/state lifetimes retain their usual contract.
    virtual bool SupportsTargetSnapshots()const{return false;}
    // Read-only native staging requirement;must not create targets or submit GPU work.
    virtual size_t TargetTransferBytes(const temp_recomp::TargetSnapshotDescription&)const{throw std::logic_error("Target transfer byte query unavailable");}
    virtual std::shared_ptr<const temp_recomp::TargetSnapshot> ExportTarget(const Surface&,bool,size_t=64u*1024*1024){throw std::logic_error("Exact target export unavailable");}
    virtual void ImportTarget(const Surface&,std::shared_ptr<const temp_recomp::TargetSnapshot>,size_t=64u*1024*1024){throw std::logic_error("Exact target import unavailable");}
    // Allocation only: callable from the source producer without a GPU reply.
    virtual std::shared_ptr<temp_recomp::GeometryUpload> BeginGeometryUpload(const Assembled&){throw std::logic_error("Native producer geometry upload unavailable");}
    // Borrow an existing native range before capturing the producer's packet.
    // This probes capacity without queueing graphics work or waiting for a GPU reply.
    virtual std::shared_ptr<temp_recomp::OrderedGeometryReservation> ReserveOrderedGeometry(
        const temp_recomp::GeometryStorageLayout&, const temp_recomp::OrderedGeometryDispatch&) { return {}; }
    virtual bool PlanCertifiedIndexedGeometry(const temp_recomp::IndexedPackerBindingRecipe&,
        const temp_recomp::GeometryStorageLayout&, const temp_recomp::IndexedPackerGpuInput&,
        temp_recomp::OrderedGeometryDispatch&) const noexcept { return false; }
    virtual void BindGeometryRendererThread(){}
    virtual bool SupportsRecordedGeometry()const{return false;}
    virtual bool SupportsGeometryReadback()const{return false;}
    virtual std::shared_ptr<const temp_recomp::GeometryRecord>ExportGeometry(std::shared_ptr<const temp_recomp::GeometryRecord>,size_t=64u*1024*1024){throw std::logic_error("Native geometry export unavailable");}
    virtual void DrawRecordedGeometry(const State&,uint32_t,std::shared_ptr<const temp_recomp::GeometryRecord>){throw std::logic_error("Backend lacks recorded native geometry");}
    virtual uint64_t StatePublicationEpoch()const{return 0;}
    virtual void DrawRecordedSnapshot(RecordedStateSnapshot&snapshot,uint32_t count,std::shared_ptr<const temp_recomp::GeometryRecord>geometry){
        // Direct/reference consumers keep the strict existing path;the scope
        // restores source marks unless a queue accepts this publication.
        DrawRecordedGeometry(snapshot.Get(),count,std::move(geometry));
    }
    virtual bool SupportsHostVertices() const { return false; }
    virtual void DrawHostVertices(const State&, uint32_t, uint32_t, const VertexBuffer&) {
        throw std::logic_error("Backend does not support native host vertices");
    }
    // Try fused float4 packing/capture. False consumes no state or source.
    // Packed layout must already be bound; input may be reused after return.
    virtual bool TryDrawHostRegisters(const State&,uint32_t,uint32_t,uint16_t,std::span<const float>) {return false;}
    virtual void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects_va,
                      uint32_t dst_points_va) = 0;
    virtual bool SupportsHostCopies()const{return false;}
    virtual bool SupportsSourceCopies(const Surface&,const Surface&)const{return false;}
    virtual void CopyHost(const Surface&,const Surface&,CopyRegions){throw std::logic_error("Backend lacks native copies");}
    virtual void Present(const Surface& front) = 0;
    // What a title drew into the picture on the screen, with no swap: shown without the frame cap or a display wait
    virtual void PresentProgress(const Surface& front) { Present(front); }
    // the CPU is about to touch this resource's memory: write GPU results back first. size: the surface's bytes in
    // guest memory, 0 when unknown; a read-back that would write more than size is refused
    virtual void Sync(uint32_t data_va, uint32_t size) = 0;
    // a lock that does not wait for the GPU (NOOVERWRITE): a result a frame or two old is what the console gives too
    virtual void SyncLate(uint32_t data_va, uint32_t size) = 0;
    // SyncLate in two for the render thread: DeliverLate (any thread) writes the newest finished copy to guest memory,
    // false when there is none recent; RecordLate (in order with the draws) starts a copy for a later lock
    virtual bool DeliverLate(uint32_t /*data_va*/, uint32_t /*size*/) { return false; }
    virtual void RecordLate(uint32_t) {}
    // Publish recorded calls to the CPU renderer without waiting. Synchronous backends need no action.
    virtual void Kick() {}
    // Completion markers never execute guest code. A threaded consumer records
    // the marker in command order and submits it without waiting on the producer.
    // The sink remains owned until processing ends; signal success only after
    // actual GPU completion, not submission or CPU batch consumption.
    virtual bool SupportsCompletionMarkers() const { return false; }
    virtual bool AsyncCompletionMarkers() const { return false; }
    virtual bool SupportsCompletionBoundaries() const { return false; }
    virtual bool SupportsCompletionPresentation() const { return false; }
    // Only an actually delivered,unreturned callback at this backend boundary.
    // Caller keeps captured surface backing alive until this blocking request returns.
    virtual void PresentFromCompletion(const Surface&,temp_recomp::CompletionMarker) {
        throw std::logic_error("Native completion presentation unavailable");
    }
    // Producer may continue, but subsequent render commands wait until the
    // consumer acknowledges this actual-GPU-completion notification.
    // Required source-library display boundary. Its callback may submit one
    // captured native surface with an optional owned 3x256-byte gamma ramp.
    // This is independent of the experimental generic callback display flag.
    virtual bool SupportsSourceCompletions() const { return false; }
    virtual void QueueSourceCompletion(temp_recomp::CompletionMarker) {
        throw std::logic_error("Native source GPU completion unavailable");
    }
    virtual void SetSourceGamma(const uint8_t*) {
        throw std::logic_error("Exact source gamma unavailable");
    }
    virtual bool SupportsSourcePresentation() const { return false; }
    virtual void QueueSourcePresentationBoundary(temp_recomp::CompletionMarker) {
        throw std::logic_error("Native source presentation boundary unavailable");
    }
    virtual void PresentSourceFromCompletion(const Surface&,temp_recomp::CompletionMarker,std::span<const uint8_t>) {
        throw std::logic_error("Native source completion presentation unavailable");
    }
    virtual void QueueCompletionBoundary(temp_recomp::CompletionMarker) {
        throw std::logic_error("Native completion boundaries unavailable");
    }
    virtual void QueueCompletion(temp_recomp::CompletionMarker) {
        throw std::logic_error("Native completion markers unavailable");
    }
    virtual void StopCompletionRetirement() {}
    virtual void Flush() = 0;
    virtual void SetGamma(const uint8_t* ramp /*3 x 256*/) = 0;

    // CPU publication/ownership tokens. These do not prove GPU completion.
    virtual uint32_t Fence() { return ++fence_; }
    // Public CPU fence insertion must make progress even without a later draw or present.
    virtual uint32_t InsertFence() { return Fence(); }
    virtual bool FencePending(uint32_t) { return false; }
    virtual void WaitFence(uint32_t) {}
    virtual bool SupportsDeviceBusy() const { return false; }
    // Includes pending CPU publication and native GPU fences. No GPU wait.
    virtual bool DeviceBusy() { throw std::logic_error("Native device status unavailable"); }
    virtual DeviceProgress ReadDeviceProgress() { throw std::logic_error("Native device progress unavailable"); }
    virtual bool SupportsDeviceFences() const { return false; }
    virtual DeviceFence InsertDeviceFence() { throw std::logic_error("Native GPU fences unavailable"); }
    virtual bool DeviceFencePending(DeviceFence) { throw std::logic_error("Native GPU fences unavailable"); }
    // Concurrent observation only:no queue submission,resource mutation or wait.
    // Backend lifetime/initialization remain owned by its existing caller.
    virtual bool SupportsDeviceFenceObservation()const{return false;}
    virtual bool ObserveDeviceFence(DeviceFence){throw std::logic_error("Concurrent native GPU fence observation unavailable");}
    virtual void WaitDeviceFence(DeviceFence) { throw std::logic_error("Native GPU fences unavailable"); }
    // Transfers one ended report to native completion delivery. It may then be
    // consumed only by that result owner;ordinary reads of the same ID reject.
    virtual bool SupportsVisibilityDelivery()const{return false;}
    virtual void QueueVisibilityResult(VisibilityReport,std::shared_ptr<VisibilityResultState>){throw std::logic_error("Native visibility delivery unavailable");}
    // Caller-owned End installs its single-use result before any native
    // completion can run. No ordinary report ID is returned for a second reader.
    virtual bool SupportsOwnedVisibilityResults()const{return false;}
    virtual void EndVisibilityReportInto(VisibilityResultBinding){throw std::logic_error("Owned native visibility results unavailable");}
    virtual bool SupportsVisibilityReports()const{return false;}
    virtual void BeginVisibilityReport(){throw std::logic_error("Native visibility reports unavailable");}
    virtual VisibilityReport EndVisibilityReport(){throw std::logic_error("Native visibility reports unavailable");}
    virtual std::optional<VisibilityResult> ReadVisibilityReport(VisibilityReport){throw std::logic_error("Native visibility reports unavailable");}
    // Complete queued CPU observations only; never wait for an unfinished GPU query.
    virtual void OrderVisibilityReads() {}
    virtual void WaitVisibilityReport(VisibilityReport){throw std::logic_error("Native visibility reports unavailable");}
    // Wait for this report and complete the ordinary full Flush/reclamation
    // boundary. The result remains available to its existing Read owner.
    virtual void CompleteVisibilityReport(VisibilityReport report){WaitVisibilityReport(report);Flush();}
    virtual bool SupportsMemoryRegions()const{return false;}
    virtual void UpdateMemoryRegion(uint32_t,const MemoryRegion&){throw std::logic_error("Native allocation regions unavailable");}
    virtual bool Busy(uint32_t /*resource*/) { return false; }
    virtual void WaitResource(uint32_t /*resource*/) {}

    // Separate from numeric native DeviceFence values. Direct backends use
    // their native fence;queued backends may reserve an opaque binding first.
    virtual bool SupportsGpuWorkMarkers()const{return SupportsDeviceFences();}
    virtual GpuWorkMarker InsertGpuWorkMarker(){return {InsertDeviceFence().value};}
    virtual bool GpuWorkPending(GpuWorkMarker marker){return DeviceFencePending({marker.value});}
    virtual void WaitGpuWorkMarker(GpuWorkMarker marker){WaitDeviceFence({marker.value});}
    virtual bool SupportsGpuWorkObservation()const{return false;}
    virtual bool ObserveGpuWork(GpuWorkMarker){throw std::logic_error("Concurrent GPU work observation unavailable");}

    // Producer-side hints for accepted immutable geometry. Zero disables the
    // route, one means no real compile has occurred, and later values signal
    // compilation without publishing any GPU or guest state.
    virtual uint64_t QueuedVertexShaderGeneration() const noexcept { return 0; }
    virtual void PrepareQueuedVertexShader(const State&,const temp_recomp::GeometryRecord&,uint32_t) noexcept {}

    virtual bool SupportsRetainedRenderTargets() const { return false; }
    virtual void DiscardRenderTargetBacking(uint32_t, uint32_t) {
        throw std::logic_error("Native render target backing discard unavailable");
    }
    virtual void SyncAliasedColor(uint32_t, uint32_t) {
        throw std::logic_error("Exact aliased color publication unavailable");
    }
    virtual bool SupportsPackedDepthReadback() const { return false; }
    virtual temp_recomp::GuestDepthReadback ReadGuestLinearDepth(const Surface&) {
        throw std::logic_error("Native guest depth readback unavailable");
    }
    virtual std::vector<RetainedRenderTargetPtr> TakeRetainedRenderTargets(std::span<const RetainedTargetBinding>) {
        throw std::logic_error("Native retained render targets unavailable");
    }
    virtual bool RestoreRetainedRenderTarget(const RetainedTargetBinding&, RetainedRenderTargetPtr&) { return false; }

    // The queued backend has already published a later ordered GPU marker.
    virtual VisibilityReport EndVisibilityReportBeforeWorkMarker() { return EndVisibilityReport(); }

private:
    uint32_t fence_ = 0;
};

// the same backend driven from a thread of its own: calls return once recorded
std::unique_ptr<Backend> CreateThreadedBackend(std::unique_ptr<Backend> inner, std::unique_ptr<PaletteSource> palettes = {}, std::unique_ptr<ImageSource> images = {}, std::unique_ptr<SurfaceSource> surfaces = {});
// Called by the verified source device before it submits its initial marker.
void SelectSourcePresentationGpuWork(Backend& backend);

// Shared source adapter is optional for native applications that bind pointers.
std::unique_ptr<Backend> CreateThreadedBackendWithStreams(std::unique_ptr<Backend> inner,
    std::unique_ptr<PaletteSource>,std::unique_ptr<ImageSource>,std::unique_ptr<SurfaceSource>,std::unique_ptr<VertexStreamSource>);

// perf diagnostic: the title's thread recording for the render thread, and waiting on it
inline std::atomic<uint64_t> g_perf_capture_ns{0}, g_perf_wait_ns{0}, g_perf_waits{0};
inline std::atomic<uint64_t> g_perf_fence_observation_calls[2]{}; // ordered/concurrent native polls
inline std::atomic<uint64_t> g_perf_sendstate_ns{0};  // of the capture time: state deltas + header copies per command
inline std::atomic<uint64_t> g_perf_native_streams{0}, g_perf_stream_fallbacks{0};
inline std::atomic<uint64_t> g_perf_sampler_prepares{0};
inline std::atomic<uint64_t> g_perf_native_palettes{0};
inline std::atomic<uint64_t> g_perf_hle_ns{0};        // title time inside the XDK draw calls (Walk, state, backend)
// Diagnostic subsets of fence waits; no scheduling or memory-budget changes.
inline std::atomic<uint64_t> g_perf_geometry_wait_ns[2]{},g_perf_geometry_wait_calls[2]{};
// Indexed draw count, geometry bytes, retained/unique image bytes, duplicate-only
// oversized records, truly oversized records. Only populated with XBE_PERF.
inline std::atomic<uint64_t> g_perf_indexed_payload[6]{};
inline std::atomic<uint64_t> g_perf_inline_program_cache[2]{};
inline std::atomic<uint64_t> g_perf_wait_kind_ns[6];  // read-back, resource, fence, flush, copy, next frame
inline std::atomic<uint64_t> g_perf_sync_late{0}, g_perf_sync_block{0};  // read-backs the title waited for, by cause

// Insert: save the next frame, every draw and target, under diag::CaptureDir
inline std::atomic<bool> g_capture{false};

}  // namespace gpu
