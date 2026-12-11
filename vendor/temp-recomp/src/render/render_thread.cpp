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
// The Direct3D 12 backend on a thread of its own. The title's render thread records each call with what the console
// takes at call time (state changes, resource headers, indices, rects) and goes on; vertex, texture and surface memory
// are read when the draw runs, as the console's GPU reads them after the call returns. The XDK's fences, busy checks
// and locks wait for that.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <smmintrin.h>

#include <algorithm>
#include <cassert>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <future>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <map>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../runtime/core/diag.h"
// Parked waits (Park) block as the library's own waits for the GPU and the display do: with one guest processor
// (guest_cpu.h) other guest threads run meanwhile. Tracking builds also park guest writes there.
#include "../runtime/core/guest_execution_scope.h"
#include "../runtime/core/log.h"
#include "../profiling/native_trace.h"
#include "../profiling/host_heap_observation.h"
#ifdef TEMP_RECOMP_PROFILE_GUEST_FUNCTIONS
#include "../profiling/guest_function_observation.h"
#endif
#include "native_graphics_backend.h"
#include "gpu_completion_wait_hint.h"
#include "vertex_assembly.h"
#include "register_capture.h"
#include "native_geometry/record.h"
#include "queued_producer_geometry.h"
#include "ordered_geometry_reservation.h"
#include "shader_preparation_window.h"
#include "queued_draw_shader_preparation.h"
#include "render_target_writes.h"
#include "target_snapshot.h"
#include "../runtime/queue_bytes.h"
#include "../runtime/queued_state_delta.h"
#include "queued_constant_upload.h"
#include "../runtime/render_batch_chain.h"
#include "../runtime/ordered_queue_result.h"
#include "../runtime/queued_geometry_retirement.h"
#include "../runtime/queued_surface_backing.h"
#include "surface_storage_copy.h"
#include "queued_gpu_work_markers.h"
#include "visibility_submission_policy.h"
#include "gpu_work_marker_policy.h"
#include "bound_gpu_work_wait.h"
#ifndef TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#define TEMP_RECOMP_PRODUCER_INPUT_CAPTURE 0
#endif
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "consumer_input_capture.h"
#include "target_input_capture.h"
#include "geometry_input_capture.h"
#include "state_input_capture.h"
#include "completion_input_observer.h"
#include "sync_callback_input_capture.h"
#endif
#include "native_render_queue.h"
#include "../runtime/shutdown_state.h"
#include "../runtime/display_phase.h"

namespace gpu {

namespace {

inline void ObserveTitlePresentation() {
#ifdef TEMP_RECOMP_PROFILE_GUEST_FUNCTIONS
    temp_recomp::BeginGuestFunctionObservation();
#endif
#ifdef TEMP_RECOMP_TRACY
    ZoneNamedN(presentation, "Native title presentation boundary", true);
    if (!presentation.IsActive()) return;
    FILETIME creation, exit, kernel, user;
    if (GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)) {
        const auto ticks = [](FILETIME value) {
            return (uint64_t(value.dwHighDateTime) << 32) | value.dwLowDateTime;
        };
        ZoneValueV(presentation, ticks(kernel) + ticks(user));
    }
#endif
}

// commands handed over at once, so the render thread keeps close behind and a wait is short
constexpr uint32_t kBatchCommands = 64;

// resource headers the render thread reads: common, data, lock, format, size
constexpr uint32_t kHeaderBytes = 20, kHeaderSlot = 32;
constexpr uint32_t kHeaderRing = 1u << 20;  // guest memory for header copies; a copy is renewed after half a ring

enum class WaitFor : uint8_t { ReadBack, Resource, Fence, Flush, Copy, Frame, Count };

enum class Op : uint8_t { State, Draw, HostDraw, Clear, Copy, HostCopy, Present, Sync, RecordLate, Flush, Gamma, Geometry, TargetTransfer, Completion, StopCompletionRetirement, DeviceStatus, DeviceProgress, MemoryRegion, DeviceFenceInsert, DeviceFencePending, DeviceFenceWait, VisibilityBegin, VisibilityEnd, VisibilityRead, VisibilityWait, QueuedVisibilityBegin, GeometryReadback, GpuWorkInsert, GpuWorkPending, GpuWorkWait, RetainedTargets, PackedDepthReadback, DiscardTargetBacking, SyncAliasedColor };

struct RecordedSurface {
    uint32_t header=0,data=0,format=0,size=0;
    SurfaceDescription native;
    uint32_t storage=0; // Offset+1 in existing Batch::bytes,or no storage.
};

struct Cmd {
    Op op;
    uint32_t a = 0, b = 0, c = 0, d = 0;
    float f = 0;
    uint32_t data = 0, size = 0;  // Payload location and size, or host-copy owner and flags.
    // State and Geometry use shader indices (-1 means no change). Copy,
    // present and transfers use the same words as unsigned surface offsets.
    uint32_t s1 = UINT32_MAX, s2 = UINT32_MAX;
    int32_t VertexShaderIndex() const noexcept { return std::bit_cast<int32_t>(s1); }
    int32_t PixelShaderIndex() const noexcept { return std::bit_cast<int32_t>(s2); }
    void SetVertexShaderIndex(int32_t index) noexcept { s1 = std::bit_cast<uint32_t>(index); }
    void SetPixelShaderIndex(int32_t index) noexcept { s2 = std::bit_cast<uint32_t>(index); }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    uint32_t capture_ticket=0,capture_kind=0,capture_end=UINT32_MAX;bool capture_start=false;
#endif
};

struct GeometryReadback {std::shared_ptr<const temp_recomp::GeometryRecord>source;size_t limit=0;std::promise<std::shared_ptr<const temp_recomp::GeometryRecord>>result;};

struct RecordedRetainedTargetBinding {
    RecordedSurface surface;
    uint64_t allocation;
    bool depth;
};

struct ResidentTargetTransfer {
    std::vector<RecordedRetainedTargetBinding> bindings;
    std::shared_ptr<const std::vector<uint8_t>> guest_depth;
    RetainedRenderTargetPtr incoming;
    std::vector<RetainedRenderTargetPtr> extracted;
    std::exception_ptr failure;
    bool restored = false;
};

struct TargetTransfer {
    std::shared_ptr<const temp_recomp::TargetSnapshot> snapshot;
    size_t limit = 0;
    std::promise<std::shared_ptr<const temp_recomp::TargetSnapshot>> result;
    std::unique_ptr<ResidentTargetTransfer> resident;
    std::unique_ptr<std::promise<temp_recomp::GuestDepthReadback>> packed_depth;
};

// Both replies are read after Wait observes completion of their owning batch.
struct DeviceStatusRequest { std::optional<bool> result; };
struct DeviceProgressRequest { std::optional<gpu::DeviceProgress> result; };
struct DeviceFenceRequest { gpu::DeviceFence marker;std::promise<uint64_t> result; };
struct GpuWorkRequest {
    gpu::GpuWorkMarker marker;
    // The producer-owned marker ring keeps this slot through binding
    // publication, and Threaded joins the renderer before destroying it.
    temp_recomp::GpuWorkMarkerBinding* binding;
    // Asynchronous insertion publishes its native value through the binding.
    bool report_result;
};
struct VisibilityReply {gpu::VisibilityReport report;std::optional<gpu::VisibilityResult> value;};
struct VisibilityObservation {
    gpu::VisibilityReport native_report{}; // Worker-owned binding;opaque producer identity is separate.
    gpu::VisibilityResult value{};
    std::atomic<bool> ready{false},scheduled{false};
    std::shared_ptr<gpu::VisibilityResultState>delivery;
    void Publish(const gpu::VisibilityResult&result){value=result;ready.store(true,std::memory_order_release);}
};
struct VisibilityRequest {gpu::VisibilityReport report;std::promise<VisibilityReply> result;std::shared_ptr<VisibilityObservation> observation;gpu::VisibilityResultBinding owned;};


// Explicit experimental callback presentation. Ordinary submission and callback
// acknowledgement paths keep their existing behavior until selected.
bool ReentrantCompletionPresentations(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_REENTRANT_COMPLETION_PRESENT");
        if(!v||!std::strcmp(v,"0"))return false;
        if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_REENTRANT_COMPLETION_PRESENT must be0or1");}();
    return enabled;
}
struct CompletionPresentation {
    Surface front;
    temp_recomp::CompletionMarker marker;
    temp_recomp::SynchronousQueueResult result;
    std::array<uint8_t,768> gamma;
    bool has_gamma;
    bool presented = false;

    CompletionPresentation(const Surface& surface, const temp_recomp::CompletionMarker& completion,
                           std::span<const uint8_t> ramp)
        : front(surface), marker(completion), has_gamma(!ramp.empty()) {
        if (has_gamma) std::copy(ramp.begin(), ramp.end(), gamma.begin());
    }
};

struct Batch {
    std::shared_ptr<temp_recomp::QueuedGeometryRange> producer_range;
    bool producer_tried = false;
    uint64_t id = 0;
    Batch* queue_next = nullptr;
    size_t geometry_private_bytes = 0;
    std::vector<Cmd> cmds;
    size_t embedded_updates = 0;
    size_t LogicalCommands() const noexcept { return cmds.size() + embedded_updates; }
    temp_recomp::QueueBytes bytes;
    std::vector<std::shared_ptr<VertexShader>> vs;
    std::vector<std::shared_ptr<PixelShader>> ps;
    std::vector<std::shared_ptr<const FixedPixelProgram>> fixed;
    std::vector<std::shared_ptr<const temp_recomp::GeometryRecord>> geometries;
    std::vector<std::shared_ptr<TargetTransfer>> transfers;
    std::vector<std::shared_ptr<GeometryReadback>>geometry_readbacks;
    std::vector<std::shared_ptr<DeviceStatusRequest>> statuses;
    std::vector<std::shared_ptr<DeviceProgressRequest>> progress;
    std::vector<std::shared_ptr<DeviceFenceRequest>> device_fences;
    std::vector<GpuWorkRequest> work_markers;
    std::vector<std::shared_ptr<VisibilityRequest>> visibility;
    std::vector<temp_recomp::CompletionMarker> completions;
    mutable std::vector<temp_recomp::QueuedSurfaceCopyOwner> surface_copy_owners;

    size_t StorageCapacity() const noexcept {
        const auto arrays = [](const auto&... vectors) {
            return (size_t{0} + ... + (vectors.capacity() * sizeof(vectors[0])));
        };
        return sizeof(Batch) + bytes.capacity() + arrays(cmds, vs, ps, fixed, geometries, transfers,
            geometry_readbacks, statuses, progress, device_fences, work_markers, visibility,
            completions, surface_copy_owners);
    }
};
using BatchChain = temp_recomp::RenderBatchChain<Batch, &Batch::queue_next>;

// the plain data in State, around its shader pointers and the resource headers (sent as copies); the transforms are
// all drawn with (world 1-3 by vertex blending). Stop at the last API field, excluding alignment padding before dirty.
struct Range {
    size_t off, len;
};
size_t At(const State& s, const void* p) { return size_t(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(&s)); }
std::vector<Range> StateRanges() {
    static const State s;
    if (At(s, &s.dirty) + sizeof(s.dirty) != sizeof(State))
        LOGE("render thread: State::dirty is not State's last member, the state after it is never sent");
    const size_t scissor_start = At(s, &s.scissor_count);
    // The clip ends in alignment bytes, which don't describe raster coverage.
    const size_t clip_end = At(s, &s.surface_clip.samples) + sizeof(s.surface_clip.samples);
    return {
        {At(s, &s.pixel_texture), At(s, &s.rs) - At(s, &s.pixel_texture)},
        {At(s, &s.rs), sizeof(s.rs) + sizeof(s.tss)},
        {At(s, &s.pipeline), At(s, &s.textures) - At(s, &s.pipeline)},
        {At(s, &s.index_buffer), At(s, &s.vs) - At(s, &s.index_buffer)},
        {At(s, &s.vsc), At(s, &s.rt) - At(s, &s.vsc)},
        {scissor_start, clip_end - scissor_start},
        {At(s, &s.transforms.view), 2 * sizeof(Matrix4)},
        {At(s, &s.transforms.texture), sizeof(s.transforms.texture)},
        {At(s, &s.transforms.world), sizeof(s.transforms.world)},
        {At(s, &s.material), At(s, &s.pixel_controls) + sizeof(s.pixel_controls) - At(s, &s.material)},
    };
}

// SendState traverses these in address order. Classify source-only fields
// once because a dirty block can contain both native and source fields.
struct StatePiece {
    uint16_t off;
    uint8_t len;
    bool source_table;
};
static_assert(offsetof(State, dirty) <= UINT16_MAX && State::kBlock <= UINT8_MAX);

std::vector<StatePiece> StatePieces() {
    constexpr size_t source_begin = offsetof(State, rs);
    constexpr size_t source_end = offsetof(State, tss) + sizeof(State::tss);
    std::vector<StatePiece> pieces;
    for (const Range& range : StateRanges()) {
        const size_t end = range.off + range.len;
        for (size_t off = range.off; off < end;) {
            const size_t to = std::min(end, (off / State::kBlock + 1) * State::kBlock);
            pieces.push_back({uint16_t(off), uint8_t(to - off), off >= source_begin && to <= source_end});
            off = to;
        }
    }
    std::sort(pieces.begin(), pieces.end(),
              [](const StatePiece& a, const StatePiece& b) { return a.off < b.off; });
    return pieces;
}

// equal bytes, 16 at a time
bool Same(const uint8_t* a, const uint8_t* b, size_t n) {
    if(n==64){
        __m128i diff=_mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a)),_mm_loadu_si128(reinterpret_cast<const __m128i*>(b)));
        diff=_mm_or_si128(diff,_mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a+16)),_mm_loadu_si128(reinterpret_cast<const __m128i*>(b+16))));
        diff=_mm_or_si128(diff,_mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a+32)),_mm_loadu_si128(reinterpret_cast<const __m128i*>(b+32))));
        diff=_mm_or_si128(diff,_mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a+48)),_mm_loadu_si128(reinterpret_cast<const __m128i*>(b+48))));
        return _mm_testz_si128(diff,diff)!=0;
    }
    size_t i = 0;
    __m128i diff = _mm_setzero_si128();
    for (; i + 16 <= n; i += 16)
        diff = _mm_or_si128(diff, _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i)),
                                                _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i))));
    if (!_mm_testz_si128(diff, diff)) return false;
    return i == n || !std::memcmp(a + i, b + i, n - i);
}

using Clock = std::chrono::steady_clock;
uint64_t Ns(Clock::time_point t) { return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count()); }

// perf diagnostic: when a leaf started, read off the clock only with XBE_PERF
struct PerfTimer {
    bool on = diag::Perf();
    Clock::time_point t = on ? Clock::now() : Clock::time_point{};
    void Add(std::atomic<uint64_t>& leaf) const {
        if (on) leaf += Ns(t);
    }
};

constexpr uint32_t kUnmarkedLogs = 32;  // XBE_STATE_VERIFY: state pieces named at most

class Threaded final : public Backend, public temp_recomp::ProducerGeometryQueue {
    using GeometryDependencies = temp_recomp::QueuedGeometryRetirement::Dependencies;

    struct GeometryAdmission {
        GeometryAdmission(const temp_recomp::GeometryRecord& geometry, GeometryDependencies& dependencies)
            : geometry(geometry), dependencies(dependencies) {}

        ~GeometryAdmission() {
            while (inserted_count) dependencies.erase(inserted[--inserted_count]);
        }

        void Commit(uint64_t batch) noexcept {
            for (unsigned n = 0; n < reused_count; ++n) reused[n]->second.last_batch = batch;
            for (unsigned n = 0; n < inserted_count; ++n) inserted[n]->second.last_batch = batch;
            inserted_count = 0;
        }

        const temp_recomp::GeometryRecord& geometry;
        GeometryDependencies& dependencies;
        std::array<GeometryDependencies::iterator, 9> inserted, reused;
        unsigned inserted_count = 0, reused_count = 0;
        size_t private_bytes = 0, bytes = 0;
    };

public:
    explicit Threaded(std::unique_ptr<Backend> inner, std::unique_ptr<PaletteSource> palettes = {}, std::unique_ptr<ImageSource> images = {}, std::unique_ptr<SurfaceSource> surfaces = {},std::unique_ptr<VertexStreamSource> streams = {},
                      temp_recomp::RenderQueueGuestMemory guest_memory = {})
        : inner_(std::move(inner)), guest_memory_(guest_memory),
        stream_source_(std::move(streams)),
        surface_source_(std::move(surfaces)),
        image_source_(std::move(images)),
        palette_source_(std::move(palettes)),
        capture_state_(inner_->RecordedStateMode(true)), pieces_(StatePieces()) {
        for (uint32_t i = 0; i < pieces_.size(); i++) {
            const auto& piece = pieces_[i];
            const size_t block = piece.off / State::kBlock;
            auto& [from, end] = block_pieces_[block];
            if (from == end) from = uint16_t(i);
            end = uint16_t(i + 1);
            const uint64_t bit = uint64_t{1} << (block % 64);
            published_blocks_[block / 64] |= bit;
            if (!piece.source_table) native_blocks_[block / 64] |= bit;
        }
        reported_.resize(pieces_.size());
        if (verify_)
            LOGR("render thread: XBE_STATE_VERIFY, all %zu state pieces compared on every command, a change no write "
                 "marked is logged",
                 pieces_.size());
        else if (all_)
            LOGR("render thread: XBE_NO_STATE_DIRTY, all %zu state pieces compared on every command", pieces_.size());
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        inner_->SetConsumerInputClock(input_clock_);
#endif
        if(gpu::NativeVisibilityDeliveryEnabled()&&(!inner_->SupportsVisibilityDelivery()||!QueuedVisibilityReads()||!QueuedVisibilityEnds()))
            throw std::logic_error("Native visibility delivery requires owned native storage and queued report identities");
        auto initial = std::make_unique<Batch>();
        initial->id = ++next_id_;
        BindQueuedDrawPreparation();
        cur_ = initial.get();
        worker_ = std::thread([this] { Run(); });
        initial.release();
    }
    ~Threaded() override {
        {
            std::lock_guard lock(m_);
            stop_ = true;
        }
        cv_.notify_all();
        temp_recomp::CompletionMarker boundary;
        {std::lock_guard lock(completion_present_mutex_);boundary=completion_boundary_;}
        if(boundary.sink&&boundary.sink->SupportsAcknowledgementService())boundary.sink->WakeAcknowledgementService();
        // Queued host data and state must outlive every consumer, including shutdown.
        if (worker_.joinable()) worker_.join();
#if defined(TEMP_RECOMP_QUEUE_RETIREMENT_DIAGNOSTICS) && TEMP_RECOMP_QUEUE_RETIREMENT_DIAGNOSTICS
        if(measure_retirement_)LOGR("native batch retirement: batches %llu elapsed_ns %llu",
            static_cast<unsigned long long>(retired_storage_batches_),static_cast<unsigned long long>(retired_storage_ns_));
#endif
        delete cur_;
        // The free chain reuses the most recent batch first. Destroy retired
        // owners in the same order in which the worker returned them.
        BatchChain retired;
        while (auto* batch = free_.PopFront()) retired.PushFront(batch);
        while (auto* batch = retired.PopFront()) delete batch;
        if (ring_) guest_memory_.release_scratch(ring_);
    }

#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    std::unique_ptr<temp_recomp::CallbackCaptureScope> BeginSynchronousCallbackCapture(uint32_t flags,uint32_t function,uint32_t context)noexcept override {
        return sync_callback_trace_?sync_callback_trace_->Begin(flags,function,context):nullptr;
    }
#endif
    bool Init(uint32_t width, uint32_t height) override {
        if (!inner_->Init(width, height)) return false;
        vertex_hints_.Reset(inner_->QueuedVertexShaderGeneration());
        BindQueuedDrawPreparation();
        return true;
    }
    bool UsesSourceStateTables() const override {return inner_->UsesSourceStateTables();}

    bool SupportsHostCopies()const override{return inner_->SupportsHostCopies();}
    bool SupportsSourceCopies(const Surface&a,const Surface&b)const override{return inner_->SupportsSourceCopies(a,b);}
    bool SupportsHostSurfaceTargets() const override { return inner_->SupportsHostSurfaceTargets(); }
    bool SupportsHostVertexPrograms() const override { return inner_->SupportsHostVertexPrograms(); }
    void PrepareVertexShader(const VertexShader& shader) override { inner_->PrepareVertexShader(shader); }
    void StopShaderPreparation() override { inner_->StopShaderPreparation(); }
    bool SupportsHostPixelCombiners() const override { return inner_->SupportsHostPixelCombiners(); }
    bool SupportsHostFixedPixels() const override { return inner_->SupportsHostFixedPixels(); }
    bool SupportsHostVertexLayouts() const override { return inner_->SupportsHostVertexLayouts(); }
    bool SupportsHostImages() const override { return inner_->SupportsHostImages(); }
    uint8_t SampledImageStages(const State&s)const override{return inner_->SampledImageStages(s);}
    bool SupportsHostPalettes() const override { return inner_->SupportsHostPalettes(); }
    bool SupportsHostStreams() const override { return inner_->SupportsHostStreams(); }
    bool SupportsRetainedRenderTargets() const override { return inner_->SupportsRetainedRenderTargets(); }

    void DiscardRenderTargetBacking(uint32_t first, uint32_t bytes) override {
        Cmd command{Op::DiscardTargetBacking};
        command.a = first;
        command.b = bytes;
        cur_->cmds.push_back(command);
        uint64_t batch;
        try { batch = Submit(); }
        catch (...) {
            cur_->cmds.pop_back();
            throw;
        }
        // The worker discards guest publication in command order. GPU objects
        // keep their normal fence-owned lifetime independently of this wait.
        Wait(batch, WaitFor::Resource, "retire a released render target backing");
        written_.ClearRange(first, bytes);
    }
    bool SupportsPackedDepthReadback() const override { return inner_->SupportsPackedDepthReadback(); }

    temp_recomp::GuestDepthReadback ReadGuestLinearDepth(const Surface& surface) override {
        if (!SupportsPackedDepthReadback()) throw std::logic_error("Inner backend lacks packed depth readback");
        auto transfer = std::make_shared<TargetTransfer>();
        transfer->packed_depth = std::make_unique<std::promise<temp_recomp::GuestDepthReadback>>();
        auto result = transfer->packed_depth->get_future();
        Cmd command{Op::PackedDepthReadback};
        const auto sequence = SubmitSurfaceTransfer(command, transfer, surface, true);
        Wait(sequence, WaitFor::ReadBack, "packed Xbox depth readback");
        return result.get();
    }

    std::vector<RetainedRenderTargetPtr> TakeRetainedRenderTargets(std::span<const RetainedTargetBinding> bindings) override {
        if (!SupportsRetainedRenderTargets()) throw std::logic_error("Native retained target transport unavailable");
        if (bindings.empty()) return {};
        auto transfer = std::make_shared<TargetTransfer>();
        transfer->resident = std::make_unique<ResidentTargetTransfer>();
        auto& resident = *transfer->resident;
        resident.bindings.reserve(bindings.size());
        for (const auto& binding : bindings) {
            const auto captured = CaptureSurface(binding.surface, binding.depth);
            resident.bindings.push_back({RecordSurface(captured), binding.allocation, binding.depth});
        }
        const auto id = SubmitResidentTargetTransfer(transfer);
        Wait(id, WaitFor::Fence, "retain GPU targets");
        if (resident.failure) std::rethrow_exception(resident.failure);
        for (const auto& binding : resident.bindings)
            if (!binding.depth) written_.Clear(binding.surface.native.identity);
        return std::move(resident.extracted);
    }

    bool RestoreRetainedRenderTarget(const RetainedTargetBinding& binding, RetainedRenderTargetPtr& target) override {
        if (!SupportsRetainedRenderTargets() || !target) return false;
        auto transfer = std::make_shared<TargetTransfer>();
        transfer->resident = std::make_unique<ResidentTargetTransfer>();
        auto& resident = *transfer->resident;
        const auto captured = CaptureSurface(binding.surface, binding.depth);
        if (!SurfaceDescribed(captured.native)) return false;
        resident.bindings.push_back({RecordSurface(captured), binding.allocation, binding.depth});
        resident.guest_depth = binding.guest_depth;

        const auto identity = captured.native.identity;
        const bool mark_write = !binding.depth && target->HasNewerGpuContents() && !written_.Pending(identity);
        // Allocate producer dirty tracking before the worker can consume the
        // owner. A refused restore leaves exactly the old dirty entries.
        if (mark_write) written_.Mark(identity);
        resident.incoming = std::move(target);
        try {
            const auto id = SubmitResidentTargetTransfer(transfer);
            Wait(id, WaitFor::Fence, "restore a retained GPU target");
        } catch (...) {
            target = std::move(resident.incoming);
            if (mark_write && !resident.restored) written_.Clear(identity);
            throw;
        }

        target = std::move(resident.incoming);
        if (mark_write && !resident.restored) written_.Clear(identity);
        if (resident.failure) std::rethrow_exception(resident.failure);
        return resident.restored;
    }

private:
    uint64_t SubmitResidentTargetTransfer(const std::shared_ptr<TargetTransfer>& transfer) {
        return SubmitOwnedTargetTransfer(Cmd{Op::RetainedTargets}, transfer);
    }

    uint64_t SubmitOwnedTargetTransfer(Cmd command, const std::shared_ptr<TargetTransfer>& transfer,
                                       uint64_t* resource_use = nullptr) {
        command.a = uint32_t(cur_->transfers.size());
        cur_->transfers.push_back(transfer);
        try { cur_->cmds.push_back(command); }
        catch (...) {
            cur_->transfers.pop_back();
            throw;
        }
        try {
            return SubmitPrepared([&]() noexcept {
                if (resource_use) *resource_use = cur_->id;
            });
        } catch (...) {
            // Submit only throws before publishing the batch. Remove the
            // otherwise retryable command before returning its resources.
            cur_->cmds.pop_back();
            cur_->transfers.pop_back();
            throw;
        }
    }

    uint64_t SubmitSurfaceTransfer(Cmd command, const std::shared_ptr<TargetTransfer>& transfer,
                                   const Surface& surface, bool depth, bool writes_target = false) {
        const auto captured = CaptureSurface(surface, depth);
        const auto resource = SurfaceResource(surface);
        const auto target = writes_target ? WrittenAddress(surface) : std::nullopt;
        const auto bytes_before = cur_->bytes.size();
        bool new_use = false, new_write = false;
        try {
            command.s1 = RecordQueuedSurface(captured);
            auto* use = ResourceUseSlot(resource, &new_use);
            if (target && !written_.Pending(*target)) {
                written_.Mark(*target);
                new_write = true;
            }
            return SubmitOwnedTargetTransfer(command, transfer, use);
        } catch (...) {
            // The rejected request cannot keep borrowed surface metadata or
            // advertise a read/write dependency that the renderer never saw.
            cur_->bytes.Truncate(bytes_before);
            if (new_use) DropResourceUseSlot(resource);
            if (new_write) written_.Clear(*target);
            throw;
        }
    }

    void ExecuteResidentTargetTransfer(const Batch& batch, ResidentTargetTransfer& request) {
        try {
            if (request.incoming) {
                const auto& binding = request.bindings.front();
                RetainedTargetBinding captured{ReadSurface(batch, binding.surface), binding.allocation,
                                               binding.depth, std::move(request.guest_depth)};
                request.restored = inner_->RestoreRetainedRenderTarget(captured, request.incoming);
                return;
            }
            std::vector<RetainedTargetBinding> captured;
            captured.reserve(request.bindings.size());
            for (const auto& binding : request.bindings)
                captured.push_back({ReadSurface(batch, binding.surface), binding.allocation, binding.depth});
            request.extracted = inner_->TakeRetainedRenderTargets(captured);
        } catch (...) {
            request.failure = std::current_exception();
        }
    }

public:

    bool SupportsTargetSnapshots()const override{return inner_->SupportsTargetSnapshots();}
    size_t TargetTransferBytes(const temp_recomp::TargetSnapshotDescription&description)const override{return inner_->TargetTransferBytes(description);}
    std::shared_ptr<const temp_recomp::TargetSnapshot> ExportTarget(const Surface& surface, bool depth,
                                                                  size_t limit) override {
        if (!SupportsTargetSnapshots()) throw std::logic_error("Inner backend lacks exact target export");
        ValidateNativeSurface(surface, SupportsHostSurfaceTargets(), depth);
        auto request = std::make_shared<TargetTransfer>();
        request->limit = limit;
        auto result = request->result.get_future();
        Cmd command{Op::TargetTransfer};
        command.b = depth;
        const auto sequence = SubmitSurfaceTransfer(command, request, surface, depth);
        Wait(sequence, WaitFor::ReadBack, "exact native target export");
        return result.get();
    }

    void ImportTarget(const Surface& surface, std::shared_ptr<const temp_recomp::TargetSnapshot> snapshot,
                      size_t limit) override {
        if (!SupportsTargetSnapshots()) throw std::logic_error("Inner backend lacks exact target import");
        if (!snapshot || snapshot->Bytes() > limit)
            throw std::invalid_argument("Missing or oversized exact target snapshot");
        const auto& desc = snapshot->Description();
        const bool depth = temp_recomp::IsDepthSnapshot(desc.format);
        ValidateNativeSurface(surface, SupportsHostSurfaceTargets(), depth);
        if (!SurfaceDescribed(surface.native) || SurfaceStorageBound(surface.storage) ||
            SurfaceMirrorBound(surface.storage) || surface.native.width != desc.logical_width ||
            surface.native.height != desc.logical_height)
            throw std::invalid_argument("Exact target snapshot binding differs");
        auto request = std::make_shared<TargetTransfer>();
        request->snapshot = std::move(snapshot);
        request->limit = limit;
        auto result = request->result.get_future();
        Cmd command{Op::TargetTransfer};
        command.b = depth;
        const auto sequence = SubmitSurfaceTransfer(command, request, surface, depth, true);
        Wait(sequence, WaitFor::Copy, "exact native target import");
        result.get();
    }

    std::shared_ptr<const temp_recomp::GeometryRecord> CaptureBorrowedGeometry(const Assembled& mesh,
        size_t bytes, std::span<const temp_recomp::GeometryRecord::SharedPayload> payload) override try {
        if (!producer_page_source_) return {};
        const auto size = temp_recomp::QueuedSingleStreamBytes(mesh);
        if (!size) return {};
        if (!cur_->producer_range && !cur_->producer_tried) {
            cur_->producer_tried = true;
            const auto offer = producer_page_source_->OfferProducerPages();
            if (!offer.pages) return {};
            auto range = std::make_shared<temp_recomp::QueuedGeometryRange>(offer);
            if (range->Acquire(uint32_t(size))) cur_->producer_range = std::move(range);
        }
        if (!cur_->producer_range) return {};
        return temp_recomp::TryCaptureQueuedPage(*producer_page_source_, cur_->producer_range, mesh, size, bytes, payload);
    } catch (const std::bad_alloc&) {
        return {};
    }

    bool SupportsRecordedGeometry()const override{return inner_->SupportsRecordedGeometry();}
    bool SupportsGeometryReadback()const override{return inner_->SupportsGeometryReadback();}
    std::shared_ptr<const temp_recomp::GeometryRecord>ExportGeometry(std::shared_ptr<const temp_recomp::GeometryRecord>geometry,size_t limit)override{
        if(!SupportsGeometryReadback()||!geometry)throw std::invalid_argument("Missing native geometry export");
        // Trace eligibility is checked only on the renderer worker. Reading
        // its session flags from the producer would race capture transitions.
        auto request=std::make_shared<GeometryReadback>();request->source=std::move(geometry);request->limit=limit;auto result=request->result.get_future();
        Cmd command{Op::GeometryReadback};command.a=uint32_t(cur_->geometry_readbacks.size());cur_->geometry_readbacks.push_back(request);cur_->cmds.push_back(command);
        Wait(Submit(),WaitFor::ReadBack,"exact native geometry export");return result.get();
    }
    uint64_t StatePublicationEpoch()const override{return state_publication_epoch_;}
    void DrawRecordedSnapshot(RecordedStateSnapshot&snapshot,uint32_t count,std::shared_ptr<const temp_recomp::GeometryRecord>geometry)override{
        if(snapshot.Published())throw std::invalid_argument("Recorded source snapshot was already published");
        RecordGeometry(snapshot.Get(),count,std::move(geometry),&snapshot);snapshot.Accept();
    }
    void DrawRecordedGeometry(const State&s,uint32_t count,std::shared_ptr<const temp_recomp::GeometryRecord>geometry)override{
        RecordGeometry(s,count,std::move(geometry));
    }
    void RecordGeometry(const State&s,uint32_t count,std::shared_ptr<const temp_recomp::GeometryRecord> geometry,const RecordedStateSnapshot*snapshot=nullptr){
        TEMP_XBE_ZONE("Native queued geometry publication");
        if(!SupportsRecordedGeometry())throw std::logic_error("Inner backend lacks recorded native geometry");
        if(!geometry||!count)throw std::invalid_argument("Missing recorded native geometry or shader count");
        ValidateNativeVertexBinding(s);
        GeometryAdmission admission(*geometry, geometry_dependencies_);
        StateAppend state_append;
        std::optional<uint32_t> write_to_clear;
        std::array<uint32_t, 18> new_use_slots;
        unsigned new_use_count = 0;
        uint64_t batch;
        try {
            SendState(s, true, true, snapshot, &state_append, &admission);
            bool combine = state_append.batch == cur_ &&
                cur_->cmds.size() == state_append.commands + 1;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            combine = combine && !producer_trace_ && !consumer_trace_;
#endif
            combine = combine && cur_->cmds.back().op == Op::State;
            if (cur_->geometries.size() == cur_->geometries.capacity())
                cur_->geometries.reserve(std::max<size_t>(1, cur_->geometries.size() * 2));
            if (!combine && cur_->cmds.size() == cur_->cmds.capacity())
                cur_->cmds.reserve(std::max<size_t>(1, cur_->cmds.size() * 2));

            Cmd command{Op::Geometry};
            command.a = uint32_t(cur_->geometries.size());
            command.c = count;
            if (combine) {
                const auto& update = cur_->cmds.back();
                command.data = update.data;
                command.b = update.size;
                command.d = update.a;
                command.s1 = update.s1;
                command.s2 = update.s2;
            }

            std::array<uint64_t*, 18> uses;
            unsigned use_count = 0;
            const auto prepare_use = [&](uint32_t header) {
                bool inserted = false;
                if (auto* slot = ResourceUseSlot(header, &inserted)) uses[use_count++] = slot;
                if (inserted) new_use_slots[new_use_count++] = header;
            };
            for (auto resource : s.textures) prepare_use(resource);
            for (const auto& image : s.images) prepare_use(image.resource);
            for (const auto& palette : s.palette_views) prepare_use(palette.resource);
            for (auto resource : s.palettes) prepare_use(resource);
            prepare_use(SurfaceResource(s.rt));
            prepare_use(SurfaceResource(s.zs));

            batch = cur_->id;
            const auto commit = [&]() noexcept {
                cur_->geometries.push_back(std::move(geometry));
                if (combine) {
                    cur_->cmds.back() = command;
                    ++cur_->embedded_updates;
                } else {
                    cur_->cmds.push_back(command);
                }
                admission.Commit(batch);
                for (unsigned n = 0; n < use_count; ++n) *uses[n] = batch;
                cur_->geometry_private_bytes += admission.private_bytes;
                geometry_pending_bytes_ += admission.bytes;
                geometry_pending_batch_ = batch;
            };

            const bool submit = cur_->LogicalCommands() + 1 >= kBatchCommands || admission.bytes > geometry_budget_;
            const auto target = WrittenAddress(s.rt);
            if (target) {
                if (submit && !written_.Pending(*target)) write_to_clear = target;
                written_.Mark(*target);
            }
            if (queued_draw_preparation_ || vertex_hints_.Open())
                inner_->PrepareQueuedVertexShader(s, *geometry, count);
            if (submit) SubmitPrepared(commit);
            else commit();
        } catch (...) {
            // A state packet can contain borrowed views owned by this draw.
            // Drop it before releasing the rejected geometry's dependencies.
            RollbackStateAppend(state_append);
            if (write_to_clear) written_.Clear(*write_to_clear);
            for (unsigned n = 0; n < new_use_count; ++n)
                DropResourceUseSlot(new_use_slots[n]);
            throw;
        }
        if(admission.bytes>geometry_budget_){
            const bool profile=diag::Perf();const auto started=profile?Clock::now():Clock::time_point{};
            Wait(batch,WaitFor::Fence,"large recorded geometry");
            ReclaimCompletedGeometry();
            if(profile){g_perf_geometry_wait_ns[1]+=Ns(started);++g_perf_geometry_wait_calls[1];}
        }
    }
    bool SupportsHostVertices() const override { return inner_->SupportsHostVertices(); }
    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override {
        RecordDraw(s, prim, start, count, indices, nullptr);
    }
    void DrawHostVertices(const State& s, uint32_t prim, uint32_t count, const VertexBuffer& vertices) override {
        if (!SupportsHostVertices()) throw std::logic_error("Inner backend lacks native host vertices");
        if (!vertices.src || !vertices.stride || uint64_t(count) * vertices.stride > vertices.bytes)
            throw std::invalid_argument("Invalid native host vertex span");
        RecordDraw(s, prim, 0, count, nullptr, &vertices);
    }

    std::shared_ptr<temp_recomp::GeometryUpload>BeginGeometryUpload(const Assembled&s)override{return inner_->BeginGeometryUpload(s);}
    bool PlanCertifiedIndexedGeometry(const temp_recomp::IndexedPackerBindingRecipe& recipe,
        const temp_recomp::GeometryStorageLayout& layout, const temp_recomp::IndexedPackerGpuInput& input,
        temp_recomp::OrderedGeometryDispatch& dispatch) const noexcept override {
        if (!geometry_shared_payloads_) return false;
        temp_recomp::OrderedGeometryDispatch planned{};
        if (!inner_->PlanCertifiedIndexedGeometry(recipe, layout, input, planned) ||
            planned.input_bytes >= geometry_budget_) return false;
        dispatch = std::move(planned);
        return true;
    }
    std::shared_ptr<temp_recomp::OrderedGeometryReservation>ReserveOrderedGeometry(
        const temp_recomp::GeometryStorageLayout& layout,const temp_recomp::OrderedGeometryDispatch& dispatch)override{
        if(!geometry_shared_payloads_||dispatch.input_bytes>=geometry_budget_)return {};
        return inner_->ReserveOrderedGeometry(layout,dispatch);
    }
    bool TryDrawHostRegisters(const State& s,uint32_t prim,uint32_t count,uint16_t mask,std::span<const float> rows) override {
        if(!SupportsHostVertices()||!SupportsHostVertexLayouts()||!HasNativeVertexLayout(s)||!mask||!count)return false;
        if(count>rows.size()/64)throw std::invalid_argument("Short native register rows");
        const size_t bytes=temp_recomp::PackedFloat4Bytes(count,mask);
        // Keep the original synchronous large-host path and its lifetime/fences.
        if(bytes>kHostCopyBudget)return false;
        if(!s.vs->native_layout->MatchesPackedFloat4(mask))return false;
        VertexBuffer packed{nullptr,uint32_t(bytes),uint32_t(std::popcount(mask)*16)};
        RecordDraw(s,prim,0,count,nullptr,&packed,&rows,mask);
        return true;
    }

    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) override {
        PerfTimer perf;
        SendState(s);
        perf.Add(g_perf_sendstate_ns);
        Cmd c{Op::Clear};
        c.a = count;
        c.b = flags;
        c.c = color;
        c.d = stencil;
        c.f = z;
        if (count && rects) {
            c.data = Put(rects, size_t(count) * 16);
            c.size = count * 16;
        }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(producer_trace_)c.capture_ticket=producer_trace_->Record(4,{flags,color,count,stencil,std::bit_cast<uint32_t>(z)},1,s,producer_marks_,c.size?std::span<const uint8_t>{cur_->bytes.data()+c.data,c.size}:std::span<const uint8_t>{});
        c.capture_kind=4;
#endif
        cur_->cmds.push_back(c);
        Use(SurfaceResource(s.rt));
        Use(SurfaceResource(s.zs));
        if (flags & kClearTarget) Written(s.rt);
        perf.Add(g_perf_capture_ns);
    }

    // rects and points are taken now; the copy itself, CPU or GPU, runs in order like the console's
    void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override {
        PerfTimer perf;
        ValidateSurface(src);ValidateSurface(dst);
        Surface source=CaptureSurface(src),destination=CaptureSurface(dst);
        if(!inner_->UsesSourceStateTables()){
            if(!SupportsHostCopies()||(src_rects&&count>UINT32_MAX/sizeof(CopyRect))||(dst_points&&count>UINT32_MAX/sizeof(CopyPoint)))throw std::invalid_argument("Native copy metadata unavailable");
            CopyRegions regions;regions.behavior=CopyGpuWholeAtOrigin|CopyIgnoreIncompatible|CopyCpuWholeFirstPoint;
            if(count&&src_rects)regions.rects={reinterpret_cast<const CopyRect*>(guest_memory_.addresses.Map(src_rects)),count};
            if(count&&dst_points)regions.points={reinterpret_cast<const CopyPoint*>(guest_memory_.addresses.Map(dst_points)),count};
            RecordHostCopy(source,destination,regions,true);Use(SurfaceResource(src));Use(SurfaceResource(dst));Written(dst);perf.Add(g_perf_capture_ns);return;
        }
        Cmd c{Op::Copy};
        if(SupportsHostCopies()&&SupportsSourceCopies(source,destination)&&count<=UINT32_MAX/16&&
           !(src_rects%alignof(CopyRect))&&!(dst_points%alignof(CopyPoint))&&!(count&&dst_points&&!src_rects)){
            CopyRegions regions;
            if(count&&src_rects)regions.rects={reinterpret_cast<const CopyRect*>(guest_memory_.addresses.Map(src_rects)),count};
            if(count&&dst_points)regions.points={reinterpret_cast<const CopyPoint*>(guest_memory_.addresses.Map(dst_points)),count};
            if(ValidHostCopyRegions(regions)){RecordHostCopy(source,destination,regions);Use(SurfaceResource(src));Use(SurfaceResource(dst));Written(dst);perf.Add(g_perf_capture_ns);return;}
        }
        c.a = count;
        c.b = count && src_rects ? Scratch(guest_memory_.addresses.Map(src_rects), count * 16) : 0;
        c.c = count && dst_points ? Scratch(guest_memory_.addresses.Map(dst_points), count * 8) : 0;
        c.s1 = RecordQueuedSurface(source);
        c.s2 = RecordQueuedSurface(destination);
        cur_->cmds.push_back(c);
        Use(SurfaceResource(src));
        Use(SurfaceResource(dst));
        Written(dst);
        perf.Add(g_perf_capture_ns);
    }

    void CopyHost(const Surface&src,const Surface&dst,CopyRegions regions)override{
        if(!SupportsHostCopies())throw std::logic_error("Inner backend lacks native copies");
        ValidateSurface(src);ValidateSurface(dst);
        if(!ValidHostCopyRegions(regions))throw std::invalid_argument("Invalid native copy regions");
        RecordHostCopy(CaptureSurface(src),CaptureSurface(dst),regions);
        Use(SurfaceResource(src));Use(SurfaceResource(dst));Written(dst);
    }
    void Present(const Surface& front) override { QueuePresent(front, false); }
    void PresentProgress(const Surface& front) override { QueuePresent(front, true); }
    void QueuePresent(const Surface& front, bool progress) {
        ObserveTitlePresentation();
        PerfTimer perf;
        ValidateSurface(front);
        Cmd c{Op::Present};
        c.a = progress;
        if (!progress) {  // the flip the console shows this swap at, in b (low) and c (high)
            using Phase = temp_recomp::DisplayPhase;
            const auto flip = uint64_t(temp_recomp::TitleDisplayPhase().FlipAfter(Phase::Clock::now()).time_since_epoch().count());
            c.b = uint32_t(flip);
            c.c = uint32_t(flip >> 32);
        }
        c.s1 = RecordQueuedSurface(CaptureSurface(front));
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(producer_close_pending_){if(!producer_trace_->Active()||producer_trace_->FinalBoundary()){c.capture_end=producer_trace_->Records();producer_close_pending_=false;}else producer_trace_->Present();}
        else if(producer_trace_){producer_trace_->Present();c.capture_start=producer_trace_->Active();producer_close_pending_=c.capture_start;}
#endif
        cur_->cmds.push_back(c);
        Use(SurfaceResource(front));
        uint64_t id = Submit();
        perf.Add(g_perf_capture_ns);
        // the title records one frame while the one before it draws
        Wait(last_present_, WaitFor::Frame, nullptr);
        last_present_ = id;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(producer_trace_&&c.capture_end!=UINT32_MAX)producer_trace_->Present();
#endif
    }

    void Sync(uint32_t data, uint32_t size) override { ReadBack(data, false, size); }
    void SyncAliasedColor(uint32_t data, uint32_t size) override { ReadBack(data, false, size, true); }

    void SyncLate(uint32_t data, uint32_t size) override {
        if (!inner_->DeliverLate(data, size)) {
            if (diag::Perf()) LOG_FIRST(16, "render thread: no finished copy of %08X for a NOOVERWRITE lock, reading it back now", data);
            written_.Mark(data);
            ReadBack(data, true, size);
        }
        Cmd c{Op::RecordLate};
        c.a = data;
        cur_->cmds.push_back(c);
    }

    // Publish CPU work only; completion/guest readback retain their own waits.
    void Kick() override { if (!cur_->cmds.empty()) Submit(); }

    bool SupportsCompletionMarkers() const override { return inner_->SupportsCompletionMarkers(); }
    bool AsyncCompletionMarkers() const override { return SupportsCompletionMarkers(); }
    bool SupportsCompletionBoundaries() const override { return SupportsCompletionMarkers(); }
    bool SupportsCompletionPresentation()const override {
        return ReentrantCompletionPresentations() && SupportsCompletionBoundaries() &&
            inner_->SupportsHostSurfaceTargets() && !inner_->UsesSourceStateTables();
    }
    bool SupportsSourcePresentation()const override {
        return inner_->SupportsSourceCompletions() && SupportsCompletionBoundaries() && inner_->SupportsHostSurfaceTargets() && !inner_->UsesSourceStateTables();
    }
    void PresentFromCompletion(const Surface&front,temp_recomp::CompletionMarker marker)override {
        RequestCompletionPresentation(front,std::move(marker),{},false);
    }
    void PresentSourceFromCompletion(const Surface&front,temp_recomp::CompletionMarker marker,std::span<const uint8_t>gamma)override {
        RequestCompletionPresentation(front,std::move(marker),gamma,true);
    }
    void RequestCompletionPresentation(const Surface&front,temp_recomp::CompletionMarker marker,std::span<const uint8_t>gamma,bool source) {
        marker.Validate();
        if((source?!SupportsSourcePresentation():!SupportsCompletionPresentation()) || !marker.sink->SupportsAcknowledgementService())
            throw std::logic_error("Native completion presentation contract unavailable");
        if(front.header||!SurfaceDescribed(front.native))throw std::invalid_argument("Completion presentation requires a captured native surface");
        ValidateSurface(front);ValidateNativeSurface(front,true,false);
        if(!gamma.empty()&&gamma.size()!=768)throw std::invalid_argument("Invalid native presentation gamma size");
        CompletionPresentation request(front, marker, gamma);
        {
            std::lock_guard lock(completion_present_mutex_);
            if(completion_boundary_source_!=source || completion_boundary_.sink!=marker.sink || completion_boundary_.ticket!=marker.ticket ||
                !marker.sink->DeliveryInProgress(marker.ticket))
                throw std::invalid_argument("Presentation does not own an active delivered callback");
            if(completion_presentation_running_)throw std::logic_error("Completion presentation slot occupied");
            completion_presentation_running_=true;
            completion_presentation_=&request;
        }
        std::exception_ptr wake_error;
        try { marker.sink->WakeAcknowledgementService(); }
        catch (...) { wake_error = std::current_exception(); }

        // If waking failed, withdraw an unclaimed request. If the renderer
        // already took it, keep the request alive until that work has returned.
        const auto wait = [&]() noexcept {
            std::unique_lock lock(completion_present_mutex_);
            if (wake_error && completion_presentation_ == &request) {
                completion_presentation_ = nullptr;
                completion_presentation_running_ = false;
                return;
            }
            request.result.Wait(completion_present_changed_, lock);
        };
        wait();
        if (wake_error) std::rethrow_exception(wake_error);
        request.result.Rethrow();
        if (!request.presented)
            throw std::runtime_error("Callback returned before its presentation completed");
    }
    void ResetCompletionPresentation(std::exception_ptr failure = {}) noexcept {
        std::lock_guard lock(completion_present_mutex_);
        completion_boundary_ = {};
        completion_presentation_running_ = false;
        if (auto* pending = std::exchange(completion_presentation_, nullptr))
            pending->result.Publish(completion_present_changed_, std::move(failure));
    }
    void PresentOnWorker(const Surface& front, const Batch& active, bool progress = false) {
        if (progress) inner_->PresentProgress(front);
        else inner_->Present(front);
        if (!heap_observation_frames_[0]) return;
        const auto frame = ++observed_worker_presents_;
        if (frame != heap_observation_frames_[0] && frame != heap_observation_frames_[1]) return;

        size_t queued = 0, free = 0, queued_bytes = 0, free_bytes = 0;
        {
            std::lock_guard lock(m_);
            for (auto* batch = queue_.Front(); batch; batch = batch->queue_next) {
                ++queued;
                queued_bytes += batch->StorageCapacity();
            }
            for (auto* batch = free_.Front(); batch; batch = batch->queue_next) {
                ++free;
                free_bytes += batch->StorageCapacity();
            }
        }
        LOGR("SDK render queue memory present %llu active %zu queued %zu queued_bytes %zu free %zu free_bytes %zu",
             static_cast<unsigned long long>(frame), active.StorageCapacity(), queued, queued_bytes, free, free_bytes);
        LOGR("SDK queued state present %llu encoded_bytes %llu merged_headers %llu",
             static_cast<unsigned long long>(frame),
             static_cast<unsigned long long>(queued_state_bytes_.load(std::memory_order_relaxed)),
             static_cast<unsigned long long>(merged_state_headers_.load(std::memory_order_relaxed)));
    }
    void WaitCompletionBoundary(const temp_recomp::CompletionMarker&marker,bool source,const Batch& active){
        TEMP_XBE_ZONE("Native renderer callback acknowledgement");
        if((!source&&!ReentrantCompletionPresentations()) || !marker.sink->SupportsAcknowledgementService()){
            if(marker.sink->WaitAcknowledged(marker.ticket))return;
            if(marker.sink->Closed()&&temp_recomp::ShutdownRequested())throw temp_recomp::ShutdownCancellation{};
            throw std::runtime_error("Native completion boundary canceled or failed");
        }
        try{
            const bool acknowledged=marker.sink->WaitAcknowledgedServiced(marker.ticket,[&]{
                CompletionPresentation* request;
                {std::lock_guard lock(completion_present_mutex_);request=std::exchange(completion_presentation_, nullptr);}
                try{
                    {std::lock_guard lock(m_);if(stop_){if(temp_recomp::ShutdownRequested())throw temp_recomp::ShutdownCancellation{};throw std::runtime_error("Renderer stopped during callback");}}
                    if(!request)return;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
                    if(consumer_trace_&&consumer_trace_->SessionActive())
                        throw std::logic_error("Completion presentation requires consumer input capture disabled");
#endif
                    // Only this renderer executes the callback request. Later
                    // producer commands remain blocked until callback return.
                    if(!request->marker.sink->DeliveryInProgress(request->marker.ticket)){
                        if(request->marker.sink->Closed()&&temp_recomp::ShutdownRequested())throw temp_recomp::ShutdownCancellation{};
                        throw std::runtime_error("Callback canceled before its presentation executed");
                    }
                    if(request->has_gamma)inner_->SetSourceGamma(request->gamma.data());
                    PresentOnWorker(request->front, active);
                }catch(...){
                    if (request) {
                        std::lock_guard lock(completion_present_mutex_);
                        completion_presentation_running_ = false;
                        request->result.Publish(completion_present_changed_, std::current_exception());
                    }
                    throw;
                }
                std::lock_guard lock(completion_present_mutex_);
                completion_presentation_running_ = false;
                request->presented = true;
                request->result.Publish(completion_present_changed_);
            });
            if(!acknowledged){
                if(marker.sink->Closed()&&temp_recomp::ShutdownRequested())throw temp_recomp::ShutdownCancellation{};
                throw std::runtime_error("Native completion boundary canceled or failed");
            }
        }catch(...){ResetCompletionPresentation(std::current_exception());throw;}
        ResetCompletionPresentation();
    }

    void QueueSourcePresentationBoundary(temp_recomp::CompletionMarker marker)override {
        ObserveTitlePresentation();
        marker.Validate();
        if(!SupportsSourcePresentation()||!marker.sink->SupportsAcknowledgementService())
            throw std::logic_error("Native source presentation acknowledgement service unavailable");
        EnqueueCompletion(std::move(marker),2);
        marker_before_source_presentation_ = last_queued_marker_;
    }
    void QueueCompletionBoundary(temp_recomp::CompletionMarker marker) override {
        marker.Validate();
        if(!marker.sink->SupportsAcknowledgement())throw std::logic_error("Native completion boundary requires acknowledgement");
        EnqueueCompletion(std::move(marker),true);
    }
    void QueueCompletion(temp_recomp::CompletionMarker marker) override { EnqueueCompletion(std::move(marker),false); }
    void EnqueueCompletion(temp_recomp::CompletionMarker marker,uint32_t boundary) {
        marker.Validate();
        if (!SupportsCompletionMarkers()) throw std::logic_error("Inner backend lacks native completion markers");
        const auto command_count = cur_->cmds.size();
        const auto completion_count = cur_->completions.size();
        try {
            Cmd command{Op::Completion};
            command.a = uint32_t(completion_count);
            command.b = boundary;
            cur_->completions.push_back(marker);
            cur_->cmds.push_back(command);
            Submit(); // A marker progresses without any later draw/present.
        } catch (...) {
            // Submit can throw only before publishing. Remove this marker and
            // command before the failure notification can wake its owner.
            if (cur_->cmds.size() > command_count) cur_->cmds.pop_back();
            if (cur_->completions.size() > completion_count) cur_->completions.pop_back();
            marker.Complete(false);
            throw;
        }
    }

    void StopCompletionRetirement() override {
        try {
            cur_->cmds.push_back(Cmd{Op::StopCompletionRetirement});
            Wait(Submit(),WaitFor::Flush,"completion retirement shutdown");
        }catch(const temp_recomp::ShutdownCancellation&){
            if(!temp_recomp::ShutdownRequested())throw;
            // A canceled callback stops this queue. Its renderer thread still
            // drains actual GPU work and stops retirement before publishing exit.
            std::exception_ptr failure;
            {std::unique_lock lock(m_);done_cv_.wait(lock,[&]{return exited_;});failure=failure_;}
            if(failure)try{std::rethrow_exception(failure);}
            catch(const temp_recomp::ShutdownCancellation&){if(!temp_recomp::ShutdownRequested())throw;}
        }
    }

    void Flush() override {
        cur_->cmds.push_back(Cmd{Op::Flush});
        Wait(Submit(), WaitFor::Flush, "flush");
    }

    void SetGamma(const uint8_t* ramp) override {
        Cmd c{Op::Gamma};
        c.data = Put(ramp, 768);
        cur_->cmds.push_back(c);
    }

    uint32_t Fence() override { return uint32_t(cur_->id); }
    uint32_t InsertFence() override { return uint32_t(Submit()); }
    bool FencePending(uint32_t fence) override { return fence > done_.load(); }
    void WaitFence(uint32_t fence) override { Wait(fence, WaitFor::Fence, "fence"); }
    bool SupportsDeviceBusy() const override { return inner_->SupportsDeviceBusy(); }
    bool DeviceBusy() override {
        if(!SupportsDeviceBusy())throw std::logic_error("Inner native device status unavailable");
        {std::lock_guard lock(m_);if(failure_)std::rethrow_exception(failure_);}
        if(last_device_idle_&&cur_->cmds.empty()&&cur_->id==last_device_status_+1)return false;
        auto request=std::make_shared<DeviceStatusRequest>();
        Cmd command{Op::DeviceStatus};command.a=uint32_t(cur_->statuses.size());
        cur_->statuses.push_back(request);cur_->cmds.push_back(command);
        last_device_status_=Submit();Wait(last_device_status_,WaitFor::Fence,"native device status CPU ordering");
        const bool busy=request->result.value();last_device_idle_=!busy;return busy;
    }
    gpu::DeviceProgress ReadDeviceProgress() override {
        if(!SupportsDeviceBusy())throw std::logic_error("Inner native device progress unavailable");
        {std::lock_guard lock(m_);if(failure_)std::rethrow_exception(failure_);}
        auto request=std::make_shared<DeviceProgressRequest>();
        Cmd command{Op::DeviceProgress};command.a=uint32_t(cur_->progress.size());
        cur_->progress.push_back(request);cur_->cmds.push_back(command);
        last_device_status_=Submit();Wait(last_device_status_,WaitFor::Fence,"native device progress CPU ordering");
        const auto value=request->result.value();last_device_idle_=!value.busy;return value;
    }
    bool SupportsDeviceFences()const override{return inner_->SupportsDeviceFences();}
    uint64_t RequestDeviceFence(Op operation,gpu::DeviceFence marker={}) {
        if(!SupportsDeviceFences())throw std::logic_error("Inner native GPU fences unavailable");
        {std::lock_guard lock(m_);if(failure_)std::rethrow_exception(failure_);}
        auto request=std::make_shared<DeviceFenceRequest>();request->marker=marker;
        auto result=request->result.get_future();Cmd command{operation};
        command.a=uint32_t(cur_->device_fences.size());cur_->device_fences.push_back(request);cur_->cmds.push_back(command);
        Wait(Submit(),WaitFor::Fence,"native GPU fence CPU ordering");
        return result.get();
    }
    gpu::DeviceFence InsertDeviceFence()override{return {RequestDeviceFence(Op::DeviceFenceInsert)};}
    static int FenceObservationPolicy(){
        static const int policy=[] {const char*v=std::getenv("TEMP_RECOMP_CONCURRENT_FENCE_READ");
            if(!v)return -1; // Automatic only during the existing refresh-latency hint.
            if(!std::strcmp(v,"0"))return 0;
            if(!std::strcmp(v,"1"))return 1;
            throw std::invalid_argument("TEMP_RECOMP_CONCURRENT_FENCE_READ must be0or1");}();return policy;
    }
    bool ConcurrentFenceObservation(bool available)const{
        const int policy=FenceObservationPolicy();
        if(policy>=0)return policy!=0;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        // Capture retains the existing ordered query/result stream.
        if(consumer_trace_)return false;
#endif
        // A scheduling hint chooses query transport only. Submitted identity,
        // actual GPU completion and source-publication checks are unchanged.
        return available&&gpu::refresh_completion_wait_hint.Pending();
    }
    // A completed immutable marker needs no later CPU queue work. Pending
    // markers keep ordinary ordered transport unless concurrent reads were
    // explicitly selected or the existing refresh hint requested them.
    bool CompletedFenceObservation(bool available)const{
        if(FenceObservationPolicy()!=-1||!available)return false;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(consumer_trace_)return false; // Keep captured command/result order.
#endif
        return true;
    }
    bool DeviceFencePending(gpu::DeviceFence marker)override{
        const auto ordered=[&]{
            if(diag::Perf())++g_perf_fence_observation_calls[0];
            return RequestDeviceFence(Op::DeviceFencePending,marker)!=0;
        };
        const bool available=inner_->SupportsDeviceFenceObservation();
        const bool concurrent=ConcurrentFenceObservation(available);
        if(!concurrent&&!CompletedFenceObservation(available))return ordered();
        if(!SupportsDeviceFences()||!available)throw std::logic_error("Concurrent native GPU fence observation unavailable");
        const auto healthy=[&]{std::lock_guard lock(m_);if(failure_)std::rethrow_exception(failure_);};
        if(concurrent)healthy();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(consumer_trace_)throw std::logic_error("Concurrent native fence observation requires consumer input capture disabled");
#endif
        bool pending;
        try{pending=inner_->ObserveDeviceFence(marker);}
        catch(...){if(!concurrent)healthy();throw;}
        if(!concurrent){
            if(pending)return ordered(); // Submit retains the original failure check.
            healthy();
            TEMP_XBE_ZONE("Native completed device fence observation");TEMP_XBE_ZONE_ID(marker.value);
        }
        if(diag::Perf()){
            ++g_perf_fence_observation_calls[1];
            static const bool announced=[] {LOGR("native concurrent GPU fence observation enabled");return true;}();(void)announced;
        }
        return pending;
    }
    void WaitDeviceFence(gpu::DeviceFence marker)override{(void)RequestDeviceFence(Op::DeviceFenceWait,marker);}
    bool SupportsGpuWorkMarkers()const override{return inner_->SupportsGpuWorkMarkers();}
    void SelectSourcePresentationGpuWork() {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if (producer_trace_ || consumer_trace_) return;
#endif
        gpu_work_marker_policy_.SelectSourcePresentation(SupportsSourcePresentation() && SupportsGpuWorkMarkers());
    }
    GpuWorkMarker last_queued_marker_{}, marker_before_source_presentation_{};

    bool QueuedGpuWorkMarkers() const {
        static const auto mode = temp_recomp::ParseGpuWorkMarkerMode(std::getenv("TEMP_RECOMP_QUEUED_GPU_WORK_MARKERS"));
        return gpu_work_marker_policy_.UsesQueued(mode);
    }
    void CheckGpuWorkService(){
        if(!SupportsGpuWorkMarkers())throw std::logic_error("Inner GPU work markers unavailable");
        std::lock_guard lock(m_);if(failure_)std::rethrow_exception(failure_);
    }
    void ReserveGpuWorkCommand() {
        if(cur_->work_markers.size()==cur_->work_markers.capacity())cur_->work_markers.reserve(std::max<size_t>(1,cur_->work_markers.size()*2));
        if(cur_->cmds.size()==cur_->cmds.capacity())cur_->cmds.reserve(std::max<size_t>(1,cur_->cmds.size()*2));
    }
    uint64_t RequestGpuWork(Op operation,gpu::GpuWorkMarker marker={},temp_recomp::GpuWorkMarkerBinding* binding=nullptr){
        CheckGpuWorkService();
        ReserveGpuWorkCommand();
        Cmd command{operation};command.a=uint32_t(cur_->work_markers.size());
        cur_->work_markers.push_back({marker,binding,true});
        cur_->cmds.push_back(command);
        uint64_t sequence;
        try {
            sequence = Submit(operation == Op::GpuWorkInsert);
        } catch (...) {
            // Submit can fail before linking the batch. Leave earlier commands
            // intact and discard this request before the producer can retry.
            cur_->cmds.pop_back();
            cur_->work_markers.pop_back();
            throw;
        }
        const char*why=operation==Op::GpuWorkInsert?"native GPU work insertion CPU ordering":
            operation==Op::GpuWorkPending?"native GPU work observation CPU ordering":"native GPU work wait CPU ordering";
        Wait(sequence,WaitFor::Fence,why);
        return gpu_work_result_.Read(sequence);
    }
    gpu::GpuWorkMarker InsertGpuWorkMarker()override{
        gpu_work_marker_policy_.Begin();
        if(!QueuedGpuWorkMarkers())return {RequestGpuWork(Op::GpuWorkInsert)};
        CheckGpuWorkService();
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        // Existing live-fence operations are not replayable render commands.
        // Refuse this explicit experiment rather than claim a complete capture.
        if(consumer_trace_)throw std::logic_error("Queued GPU work markers require consumer input capture disabled");
#endif
        TEMP_XBE_ZONE("Native queued GPU work marker creation");
        if(!queued_work_markers_)queued_work_markers_=std::make_unique<temp_recomp::QueuedGpuWorkMarkers>();
        auto&markers=*queued_work_markers_;
        if(markers.Full())WaitGpuWorkMarker(markers.Oldest()); // Real completion bounds metadata.
        // All allocating admission work precedes identity reservation.
        ReserveGpuWorkCommand();
        const auto reservation = markers.PrepareReservation();
        const auto [marker, binding] = reservation;
        Cmd command{Op::GpuWorkInsert};
        command.a = uint32_t(cur_->work_markers.size());
        // The identity and command are visible together, after the active
        // batch and its replacement have both passed admission.
        SubmitPrepared([&]() noexcept {
            markers.CommitReservation(reservation);
            cur_->work_markers.push_back({marker, binding, false});
            cur_->cmds.push_back(command);
        }, true);
        last_queued_marker_ = marker;
        if(diag::Perf()){static const bool announced=[] {LOGR("native queued GPU work marker insertion enabled");return true;}();(void)announced;}
        return marker;
    }
    bool NativeGpuWorkPending(gpu::GpuWorkMarker marker,bool bound=false){
        const auto ordered=[&]{
            if(diag::Perf())++g_perf_fence_observation_calls[0];
            return RequestGpuWork(Op::GpuWorkPending,marker)!=0;
        };
        const bool available=inner_->SupportsGpuWorkObservation();
        const bool concurrent=ConcurrentFenceObservation(available);
        if(!concurrent&&!CompletedFenceObservation(available))return ordered();
        if(concurrent)CheckGpuWorkService();
        if(!available)throw std::logic_error("Concurrent GPU work observation unavailable");
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(consumer_trace_)throw std::logic_error("Concurrent GPU work observation requires consumer input capture disabled");
#endif
        bool pending;
        try{pending=inner_->ObserveGpuWork(marker);}
        catch(...){if(!concurrent)CheckGpuWorkService();throw;}
        if(!concurrent){
            // A queued binding names an already submitted fence. Its pending
            // observation does not require later renderer commands to run.
            if(pending&&!bound)return ordered(); // RequestGpuWork checks service/failure once.
            CheckGpuWorkService();
            TEMP_XBE_ZONE("Native direct GPU work observation");TEMP_XBE_ZONE_ID(marker.value);
        }
        if(diag::Perf()){++g_perf_fence_observation_calls[1];static const bool announced=[] {LOGR("native concurrent GPU fence observation enabled");return true;}();(void)announced;}
        return pending;
    }
    bool GpuWorkPending(gpu::GpuWorkMarker marker)override{
        if(!QueuedGpuWorkMarkers()||!marker.value)return NativeGpuWorkPending(marker);
        CheckGpuWorkService();
        if(!queued_work_markers_)throw std::invalid_argument("Unknown queued GPU work marker");
        const auto entry=queued_work_markers_->Resolve(marker);
        if(entry.binding&&!entry.binding->Ready()){CheckGpuWorkService();return true;}
        const bool pending=NativeGpuWorkPending(entry.retired?entry.native:entry.binding->Native(),!entry.retired);
        if(entry.retired&&pending)throw std::runtime_error("Completed GPU work marker became pending");
        if(!pending&&!entry.retired)queued_work_markers_->CompletePrefix(marker);
        return pending;
    }
    bool CompletedBoundGpuWork(const temp_recomp::GpuWorkMarkerBinding& binding) {
        if(!CompletedFenceObservation(inner_->SupportsGpuWorkObservation())||
           !binding.Ready())return false;
        const auto native=binding.Native();
        if(!native.value)return false;
        // A failed native read keeps the established ordered error path.
        try{if(inner_->ObserveGpuWork(native))return false;}
        catch(...){return false;}
        CheckGpuWorkService();
        return true;
    }

    bool WaitForPrePresentationMarker(GpuWorkMarker marker, temp_recomp::GpuWorkMarkerBinding& binding) {
        if (marker.value != marker_before_source_presentation_.value ||
            !CompletedFenceObservation(inner_->SupportsGpuWorkObservation())) return false;
        auto* waiter = dynamic_cast<temp_recomp::BoundGpuWorkWait*>(inner_.get());
        if (!waiter) return false;

        const guest_execution::Park parked;
        if (!binding.Ready()) {
            std::unique_lock lock(m_);
            binding.RequestWakeOnPublication();
            done_cv_.wait(lock, [&] { return binding.Ready() || failure_ || exited_; });
            if (failure_) std::rethrow_exception(failure_);
            if (!binding.Ready()) {
                if (temp_recomp::ShutdownRequested()) throw temp_recomp::ShutdownCancellation{};
                throw std::runtime_error("Renderer stopped before publishing a GPU work marker");
            }
        }
        if (!waiter->WaitForBoundGpuWork(binding.Native().value)) return false;
        CheckGpuWorkService();
        return true;
    }

    void WaitGpuWorkMarker(gpu::GpuWorkMarker marker)override{
        if(!QueuedGpuWorkMarkers()||!marker.value){(void)RequestGpuWork(Op::GpuWorkWait,marker);return;}
        CheckGpuWorkService();
        if(!queued_work_markers_)throw std::invalid_argument("Unknown queued GPU work marker");
        const auto entry=queued_work_markers_->Resolve(marker);
        if(entry.retired){
            if(NativeGpuWorkPending(entry.native))throw std::runtime_error("Completed GPU work marker became pending");
            return;
        }
        // The marker preceding a source presentation can finish while that
        // later presentation still owns the renderer. Its wait need not move
        // through the renderer again. The producer's later batch stays put.
        if (!CompletedBoundGpuWork(*entry.binding) && !WaitForPrePresentationMarker(marker, *entry.binding))
            (void)RequestGpuWork(Op::GpuWorkWait,{},entry.binding);
        queued_work_markers_->CompletePrefix(marker);
    }

    bool SupportsVisibilityReports()const override{return inner_->SupportsVisibilityReports();}
    static bool QueuedVisibilityReads(){
        static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_QUEUED_VISIBILITY_READ");
            if(!v||!std::strcmp(v,"1"))return true;
            if(!std::strcmp(v,"0"))return false;
            throw std::invalid_argument("TEMP_RECOMP_QUEUED_VISIBILITY_READ must be0 or1");}();
        return enabled;
    }
    static bool QueuedVisibilityEnds(){
        static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_QUEUED_VISIBILITY_END");
            if(!v)return QueuedVisibilityReads(); // Native default;explicit synchronous-read diagnostics stay synchronous.
            if(!std::strcmp(v,"0"))return false;
            if(std::strcmp(v,"1"))throw std::invalid_argument("TEMP_RECOMP_QUEUED_VISIBILITY_END must be0or1");
            if(!QueuedVisibilityReads())throw std::invalid_argument("Queued visibility End requires queued reads");
            return true;}();
        return enabled;
    }
    void CheckVisibilityService(){
        if(!SupportsVisibilityReports())throw std::logic_error("Inner native visibility reports unavailable");
        std::lock_guard lock(m_);if(failure_)std::rethrow_exception(failure_);
    }
    std::shared_ptr<VisibilityRequest> EnqueueVisibility(Op operation,gpu::VisibilityReport report={},std::shared_ptr<VisibilityObservation> observation={}){
        CheckVisibilityService();
        auto request=std::make_shared<VisibilityRequest>();request->report=report;request->observation=std::move(observation);
        Cmd command{operation};command.a=uint32_t(cur_->visibility.size());
        cur_->visibility.push_back(request);cur_->cmds.push_back(command);return request;
    }
    VisibilityReply RequestVisibility(Op operation,gpu::VisibilityReport report={},std::shared_ptr<VisibilityObservation> observation={}){
        auto request=EnqueueVisibility(operation,report,std::move(observation));auto result=request->result.get_future();
        Wait(Submit(),WaitFor::Fence,"native visibility CPU ordering");return result.get();
    }
    std::shared_ptr<VisibilityObservation> ObservedVisibility(gpu::VisibilityReport report){
        CheckVisibilityService();auto it=visibility_observations_.find(report.value);
        if(!report.value||it==visibility_observations_.end())throw std::invalid_argument("Stale/unknown native visibility report");
        return it->second;
    }
    void BeginVisibilityReport()override{
        const bool reserve=QueuedVisibilityEnds();
        if(reserve)CheckVisibilityService(); // Propagate worker failure before admission errors.
        if(reserve&&visibility_query_active_)throw std::logic_error("Nested native visibility query");
        if(reserve&&visibility_observations_.size()>=gpu::kVisibilityReportCapacity)throw std::length_error("Unconsumed native visibility reports exhausted");
        static const bool queued=[] {
            const char*value=std::getenv("TEMP_RECOMP_QUEUED_VISIBILITY_BEGIN");
            if(value&&!std::strcmp(value,"0"))return false;
            if(!value||!std::strcmp(value,"1"))return true;
            throw std::invalid_argument("TEMP_RECOMP_QUEUED_VISIBILITY_BEGIN must be0 or1");
        }();
        if(!queued){(void)RequestVisibility(Op::VisibilityBegin);if(reserve)visibility_query_active_=true;return;}
        if(!SupportsVisibilityReports())throw std::logic_error("Inner native visibility reports unavailable");
        {std::lock_guard lock(m_);if(failure_)std::rethrow_exception(failure_);}
        // Begin has no CPU result. Execute it on the existing render worker in
        // command order; End/read/wait retain their real completion boundaries.
        cur_->cmds.push_back(Cmd{Op::QueuedVisibilityBegin});if(reserve)visibility_query_active_=true;
    }
    bool SupportsOwnedVisibilityResults()const override{
        return gpu::NativeVisibilityDeliveryEnabled()&&QueuedVisibilityReads()&&QueuedVisibilityEnds()&&inner_->SupportsOwnedVisibilityResults()
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            &&!consumer_trace_
#endif
            ;
    }
    void EndVisibilityReportInto(gpu::VisibilityResultBinding binding)override{
        CheckVisibilityService(); // Actual worker failure takes priority.
        if(!SupportsOwnedVisibilityResults())throw std::logic_error("Owned visibility delivery unavailable/capture active");
        if(!binding||!binding.Result()->Pending()||!visibility_query_active_)throw std::invalid_argument("Owned visibility End scope/owner invalid");
        // Carry the move-only reservation in the existing command request.
        // There is no producer report-map entry or second Read owner to retire.
        auto request=EnqueueVisibility(Op::VisibilityEnd);
        request->owned=std::move(binding);
        try{Submit();}catch(...){request->owned.Fail(std::current_exception());throw;}
        visibility_query_active_=false;
    }
    gpu::VisibilityReport EndVisibilityReport()override{
        if(!QueuedVisibilityReads())return RequestVisibility(Op::VisibilityEnd).report;
        CheckVisibilityService();
        if(visibility_observations_.size()>=gpu::kVisibilityReportCapacity)throw std::length_error("Unconsumed native visibility reports exhausted");
        auto observation=std::make_shared<VisibilityObservation>();
        if(gpu::NativeVisibilityDeliveryEnabled()){
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(consumer_trace_)throw std::logic_error("Native visibility delivery requires consumer input capture disabled");
#endif
            observation->delivery=std::make_shared<gpu::VisibilityResultState>();
        }
        if(QueuedVisibilityEnds()){
            TEMP_XBE_ZONE("Native visibility source enqueue");
            if(!visibility_query_active_)throw std::logic_error("Native visibility End without Begin");
            if(visibility_report_serial_==UINT64_MAX)throw std::overflow_error("Native visibility identity exhausted");
            const gpu::VisibilityReport report{++visibility_report_serial_};
            TEMP_XBE_ZONE_ID(report.value);
            if(!visibility_observations_.emplace(report.value,observation).second)
                throw std::logic_error("Duplicate native visibility identity");
            try{
                // Reserve only an opaque identity. Actual End/native handle binding
                // executes in order on the worker;no result or completion is invented.
                // End does not consume request.report. Carry the opaque ID only
                // for trace correlation; the worker still obtains a real native ID.
                (void)EnqueueVisibility(Op::VisibilityEnd,report,std::move(observation));Submit();
            }catch(...){visibility_observations_.erase(report.value);throw;}
            visibility_query_active_=false;
            if(diag::Perf()){
                static const bool announced=[] {LOGR("native queued visibility end enabled");return true;}();
                (void)announced;
            }
            return report;
        }
        const auto report=RequestVisibility(Op::VisibilityEnd).report;
        observation->native_report=report;
        if(!report.value||!visibility_observations_.emplace(report.value,std::move(observation)).second)
            throw std::logic_error("Duplicate/invalid native visibility report");
        return report;
    }
    std::optional<gpu::VisibilityResult> ReadVisibilityReport(gpu::VisibilityReport report)override{
        if(!QueuedVisibilityReads())return RequestVisibility(Op::VisibilityRead,report).value;
        const auto observation=ObservedVisibility(report);
        if(observation->delivery){auto value=observation->delivery->Read();if(value)visibility_observations_.erase(report.value);return value;}
        if(!observation->ready.load(std::memory_order_acquire)&&!observation->scheduled.exchange(true,std::memory_order_acq_rel)){
            try{(void)EnqueueVisibility(Op::VisibilityRead,report,observation);Submit();}
            catch(...){observation->scheduled.store(false,std::memory_order_release);throw;}
        }
        if(!observation->ready.load(std::memory_order_acquire))return std::nullopt;
        const auto value=observation->value;visibility_observations_.erase(report.value);return value;
    }
    void WaitVisibilityReport(gpu::VisibilityReport report)override{
        TEMP_XBE_ZONE("Native visibility source wait");
        TEMP_XBE_ZONE_ID(report.value);
        if(gpu::NativeVisibilityDeliveryEnabled()){const auto observation=ObservedVisibility(report);if(!observation->delivery)throw std::logic_error("Missing native visibility delivery owner");(void)observation->delivery->Wait();return;}
        (void)RequestVisibility(Op::VisibilityWait,report,QueuedVisibilityReads()?ObservedVisibility(report):nullptr);
    }
    void CompleteVisibilityReport(gpu::VisibilityReport report)override{
        if(!gpu::NativeVisibilityDeliveryEnabled()){Backend::CompleteVisibilityReport(report);return;}
        const auto observation=ObservedVisibility(report);
        if(!observation->delivery)throw std::logic_error("Missing native visibility delivery owner");
        TEMP_XBE_ZONE("Native visibility completion checkpoint");
        TEMP_XBE_ZONE_ID(report.value);
        // Queue the SAME full Flush before waiting for the independent report.
        // Its renderer/GPU work overlaps result delivery. Both acknowledgements
        // still precede return, so callers cannot publish source bytes early.
        cur_->cmds.push_back(Cmd{Op::Flush});const auto completion=Submit();
        // The full flush covers this query. Observe its real completion and
        // reclamation first;Wait() can then resolve the ready result directly
        // instead of requiring another retirement-worker wakeup.
        Wait(completion,WaitFor::Flush,"native visibility checkpoint reclamation");
        {
            TEMP_XBE_ZONE("Native visibility source wait");TEMP_XBE_ZONE_ID(report.value);
            (void)observation->delivery->Wait();
        }
    }
    void OrderVisibilityReads()override{
        if(!QueuedVisibilityReads())return;
        CheckVisibilityService();Wait(Submit(),WaitFor::Fence,"native visibility observation CPU ordering");
    }
    bool SupportsMemoryRegions()const override{return inner_->SupportsMemoryRegions();}
    void UpdateMemoryRegion(uint32_t slot,const gpu::MemoryRegion&region)override{
        gpu::MemoryRegionBindings::Validate(slot,region);
        if(!SupportsMemoryRegions())throw std::logic_error("Inner native allocation regions unavailable");
        Cmd command{Op::MemoryRegion};command.a=slot;command.b=region.identity;command.c=region.bytes;command.d=region.row_pitch;
        // A refused transfer must leave the existing owner in place, even if
        // another operation later submits this batch.
        cur_->cmds.reserve(cur_->cmds.size() + 1);
        const auto batch = SubmitPrepared([&]() noexcept { cur_->cmds.push_back(command); });
        Wait(batch, WaitFor::Fence, "native allocation ownership transfer");
    }
    bool Busy(uint32_t resource) override {
        auto it = last_use_.find(resource);
        return it != last_use_.end() && it->second > done_.load();
    }
    void WaitResource(uint32_t resource) override {
        auto it = last_use_.find(resource);
        if (it != last_use_.end()) Wait(it->second, WaitFor::Resource, "resource");
    }

private:
    static constexpr uint32_t kHostCopyBudget = 256u << 10;
    static size_t GeometryQueueBudget(){
        const char*value=std::getenv("TEMP_RECOMP_GEOMETRY_QUEUE_KIB");
        if(!value)return 4096u<<10;
        if(!std::strcmp(value,"256"))return kHostCopyBudget;
        if(!std::strcmp(value,"1024"))return 1024u<<10;
        if(!std::strcmp(value,"4096"))return 4096u<<10;
        throw std::invalid_argument("TEMP_RECOMP_GEOMETRY_QUEUE_KIB must be 256,1024 or4096");
    }
    const size_t geometry_budget_=GeometryQueueBudget();
    static bool SharedGeometryPayloads(){
        const char*value=std::getenv("TEMP_RECOMP_GEOMETRY_SHARED_PAYLOADS");
        if(!value||!std::strcmp(value,"1"))return true;
        if(!std::strcmp(value,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_GEOMETRY_SHARED_PAYLOADS must be 0 or 1");
    }
    const bool geometry_shared_payloads_=SharedGeometryPayloads();
    GeometryDependencies geometry_dependencies_;
    temp_recomp::QueuedGeometryRetirement geometry_retirement_;

    bool ReclaimCompletedGeometry() {
        uint64_t completed;
        size_t retired_private;
        {
            std::lock_guard lock(m_);
            completed = done_.load(std::memory_order_relaxed);
            retired_private = geometry_retired_private_;
        }
        const auto released = geometry_retirement_.Reclaim(completed, retired_private, geometry_dependencies_);
        if (released > geometry_pending_bytes_) std::terminate();
        geometry_pending_bytes_ -= released;
        return released != 0;
    }

    uint64_t GeometrySpaceWaitTarget(const GeometryAdmission& admission) {
        if (admission.bytes > geometry_budget_) return geometry_pending_batch_;

        auto shortfall = geometry_pending_bytes_ - (geometry_budget_ - admission.bytes);
        constexpr size_t kLookAheadBatches = 64;
        std::array<size_t, kLookAheadBatches> releases{};
        uint64_t completed;
        size_t count;
        {
            std::lock_guard lock(m_);
            completed = done_.load(std::memory_order_relaxed);
            // Reprice with the latest retirement before predicting future releases.
            if (completed != geometry_retirement_.ObservedBatch() || completed >= geometry_pending_batch_)
                return completed;
            count = size_t(std::min<uint64_t>(geometry_pending_batch_ - completed, releases.size()));
            const auto last = completed + count;
            releases[0] = active_geometry_private_bytes_;
            for (const auto* batch = queue_.Front(); batch && batch->id <= last; batch = batch->queue_next)
                releases[batch->id - completed - 1] += batch->geometry_private_bytes;
        }

        const auto last = completed + count;
        const auto reused_end = admission.reused.begin() + admission.reused_count;
        for (auto it = geometry_dependencies_.begin(); it != geometry_dependencies_.end(); ++it) {
            const auto& dependency = it->second;
            // Releasing a dependency used by this draw would add the same bytes back to its price.
            if (dependency.last_batch > completed && dependency.last_batch <= last &&
                std::find(admission.reused.begin(), reused_end, it) == reused_end)
                releases[dependency.last_batch - completed - 1] += dependency.bytes;
        }
        for (size_t offset = 0; offset < count; ++offset) {
            if (releases[offset] >= shortfall) return completed + offset + 1;
            shortfall -= releases[offset];
        }
        return last;
    }

    void PrepareGeometryAdmission(GeometryAdmission& admission) {
        if (geometry_pending_bytes_ && done_.load() >= geometry_pending_batch_)
            ReclaimCompletedGeometry();

        using SharedPayload = temp_recomp::GeometryRecord::SharedPayload;
        const auto& geometry = admission.geometry;
        SharedPayload producer;
        if (geometry_shared_payloads_) {
            if (const auto& resource = geometry.Resource()) {
                auto shared = resource->SharedProducerSlice();
                if (shared.owner && shared.bytes) {
                    if (shared.bytes != resource->ProducerBytes())
                        throw std::invalid_argument("Inconsistent producer geometry slice price");
                    producer = {std::move(shared.owner), shared.bytes};
                    for (const auto& payload : geometry.SharedPayloads())
                        if (!producer.owner.owner_before(payload.owner) &&
                            !payload.owner.owner_before(producer.owner))
                            throw std::invalid_argument("Producer geometry already priced as a dependency");
                }
            }
        }
        admission.private_bytes = geometry_shared_payloads_ ? geometry.QueuePrivateBytes() - producer.bytes
                                                          : geometry.Bytes();
        std::array<const SharedPayload*, 9> new_payloads;
        unsigned new_count = 0;
        const auto price = [&] {
            new_count = 0;
            admission.reused_count = 0;
            admission.bytes = admission.private_bytes;
            if (!geometry_shared_payloads_) return;
            const auto add = [&](const SharedPayload& payload) {
                const auto found = geometry_dependencies_.lower_bound(payload.owner);
                if (found != geometry_dependencies_.end() &&
                    !geometry_dependencies_.key_comp()(payload.owner, found->first)) {
                    if (found->second.bytes != payload.bytes)
                        throw std::invalid_argument("Shared geometry allocation footprint changed");
                    admission.reused[admission.reused_count++] = found;
                } else {
                    if (admission.bytes > SIZE_MAX - payload.bytes)
                        throw std::length_error("Shared geometry admission overflow");
                    admission.bytes += payload.bytes;
                    new_payloads[new_count] = &payload;
                    admission.inserted[new_count++] = found;
                }
            };
            for (const auto& payload : geometry.SharedPayloads()) add(payload);
            if (producer.owner) add(producer);
        };
        price();
        const auto exceeds_budget = [&] {
            return geometry_pending_bytes_ &&
                admission.bytes > geometry_budget_ - std::min(geometry_pending_bytes_, geometry_budget_);
        };
        // Reclaim can erase insertion hints and previously charged owners.
        if (exceeds_budget() && ReclaimCompletedGeometry()) price();
        if (exceeds_budget()) {
            const bool profile = diag::Perf();
            const auto started = profile ? Clock::now() : Clock::time_point{};
            while (exceeds_budget()) {
                Wait(GeometrySpaceWaitTarget(admission), WaitFor::Fence, "recorded geometry budget");
                if (ReclaimCompletedGeometry()) price();
            }
            if (profile) {
                g_perf_geometry_wait_ns[0] += Ns(started);
                ++g_perf_geometry_wait_calls[0];
            }
        }
        // Only committed draws are visible to queue retirement. Weak keys keep
        // owner identity without extending the lifetime of the allocation.
        for (unsigned n = 0; n < new_count; ++n) {
            const auto& payload = *new_payloads[n];
            admission.inserted[n] = geometry_dependencies_.emplace_hint(admission.inserted[n],
                std::weak_ptr<const void>(payload.owner),
                temp_recomp::QueuedGeometryRetirement::Dependency{payload.bytes, 0});
            ++admission.inserted_count;
        }
    }
    uint64_t host_payload_batch_ = 0;
    uint32_t host_payload_pending_ = 0;

    void BindQueuedDrawPreparation() noexcept {
        auto* preparation = dynamic_cast<QueuedDrawShaderPreparation*>(inner_.get());
        queued_draw_preparation_ = preparation && preparation->QueuedDrawPreparationEnabled() ? preparation : nullptr;
    }

    void RecordDraw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices, const VertexBuffer* host0, const std::span<const float>* rows = nullptr, uint16_t register_mask = 0) {
        if(count&&!inner_->UsesSourceStateTables())ValidateNativeVertexBinding(s);
        // Reject unsupported explicit native input before consuming dirty marks,
        // recording deltas or changing the sent-state snapshot.
        if (!SupportsHostStreams())
            for (size_t i = 0; i < s.streams.size(); ++i)
                if ((!host0 || i != 0) && s.streams[i].data)
                    throw std::logic_error("Inner backend lacks borrowed native streams");
        PerfTimer perf;  // the capture leaf and its state part start together
        SendState(s, host0 != nullptr);
        perf.Add(g_perf_sendstate_ns);
        Cmd c{host0 ? Op::HostDraw : Op::Draw};
        c.a = prim;
        c.b = start;
        c.c = count;
        const bool borrowed_host = host0 && host0->bytes > kHostCopyBudget;
        if (host0) {
            c.b = host0->stride;
            c.size = host0->bytes;
            if (borrowed_host) {
                // The caller owns a large source until this call returns.
                c.d = 1;
            } else {
                if (done_.load() >= host_payload_batch_) host_payload_pending_ = 0;
                if (host_payload_pending_ + host0->bytes > kHostCopyBudget) {
                    Wait(host_payload_batch_, WaitFor::Fence, "host vertex data");
                    host_payload_pending_ = 0;
                    // Wait may submit cur_; state deltas remain in-order.
                }
                if(rows) {
                    c.data=cur_->bytes.Append(host0->bytes,4,[&](uint8_t* payload){
                        temp_recomp::PackFloat4RegistersInto(*rows,count,register_mask,{payload,host0->bytes});
                    });
                }else c.data = Put(host0->src, host0->bytes);
                host_payload_pending_ += host0->bytes;
                host_payload_batch_ = cur_->id;
            }
        } else if (indices) {
            c.d = 1;
            c.data = Put(indices, size_t(count) * 2);
        }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        if(producer_trace_&&producer_trace_->Active()){
            const uint32_t kind=host0?(rows?3u:2u):(indices?1u:0u);
            const auto payload=host0?(c.d?std::span<const uint8_t>{host0->src,host0->bytes}:std::span<const uint8_t>{cur_->bytes.data()+c.data,c.size}):(indices?std::span<const uint8_t>{cur_->bytes.data()+c.data,size_t(count)*2}:std::span<const uint8_t>{});
            c.capture_kind=kind;
            c.capture_ticket=producer_trace_->Record(kind,{prim,start,count,host0?host0->stride:0u,register_mask},host0?(c.d?2u:1u):(indices?1u:0u),s,producer_marks_,payload,inner_->UsesSourceStateTables()?1u:0u);
        }
#endif
        if (borrowed_host) {
            const auto target = WrittenAddress(s.rt);
            const bool new_write = target && !written_.Pending(*target);
            const auto old_bytes = cur_->bytes.size();
            const auto old_commands = cur_->cmds.size();
            uint64_t batch;
            try {
                c.data = Put(host0, sizeof(*host0));
                cur_->cmds.push_back(c);
                if (new_write) written_.Mark(*target);
                if (queued_draw_preparation_)
                    queued_draw_preparation_->PrepareQueuedDrawShader(s, prim, count, host0);
                batch = Submit();
            } catch (...) {
                // The caller's vertex storage cannot outlive this failed submission.
                cur_->cmds.resize(old_commands);
                cur_->bytes.Truncate(old_bytes);
                if (new_write) written_.Clear(*target);
                throw;
            }
            // Resource use tracking is for outstanding worker reads. The
            // synchronous draw finishes its CPU reads before returning.
            Wait(batch, WaitFor::Fence, "large host vertex data");
            host_payload_pending_ = 0;
            perf.Add(g_perf_capture_ns);
            return;
        }
        cur_->cmds.push_back(c);
        for (uint32_t tex : s.textures) Use(tex);
        for (const auto& image:s.images)Use(image.resource);
        for (const auto& view : s.palette_views) Use(view.resource);
        for (uint32_t pal : s.palettes) Use(pal);
        for (size_t i = 0; i < s.streams.size(); ++i)
            if (!host0 || i != 0) Use(s.streams[i].vb);
        Use(SurfaceResource(s.rt));
        Use(SurfaceResource(s.zs));
        Written(s.rt);
        if (queued_draw_preparation_)
            queued_draw_preparation_->PrepareQueuedDrawShader(s, prim, count, host0);
        if (cur_->LogicalCommands() >= kBatchCommands) Submit();
        perf.Add(g_perf_capture_ns);
    }

    uint32_t Put(const void* p, size_t n) {
        return cur_->bytes.Append(n,4,[&](uint8_t* payload){
            if(n)std::memcpy(payload,p,n);
        });
    }

    void ReadBack(uint32_t data, bool late, uint32_t size, bool exact_color = false) {
        // Only surfaces written since their last readback hold newer GPU data.
        if (!written_.Pending(data)) return;
        Cmd c{exact_color ? Op::SyncAliasedColor : Op::Sync};
        c.a = data;
        c.b = size;
        cur_->cmds.push_back(c);
        uint64_t batch;
        try {
            batch = Submit();
        } catch (...) {
            // Publication left the command in the current batch. Remove it
            // and retain the dirty mark so a retry queues it exactly once.
            cur_->cmds.pop_back();
            throw;
        }
        written_.Clear(data);
        (late ? g_perf_sync_late : g_perf_sync_block)++;
        Wait(batch, WaitFor::ReadBack, "read-back");
        if (diag::Perf() && logged_.insert(uint64_t(data) << 1 | (late ? 1 : 0)).second)
            LOGI("render thread: read-back of %08X for %s", data, late ? "a NOOVERWRITE lock without a finished copy" : "a lock / BlockOnResource");
    }

    // bytes the render thread reads through a guest address, in the header ring
    uint32_t Scratch(const void* p, uint32_t n) {
        // Native-only callers never need guest header storage.
        if (!ring_) ring_ = guest_memory_.AllocateScratch(kHeaderRing, 64);
        if (!ring_) throw std::bad_alloc();
        uint32_t size = (n + kHeaderSlot - 1) & ~(kHeaderSlot - 1);
        if (ring_pos_ % kHeaderRing + size > kHeaderRing) ring_pos_ += kHeaderRing - ring_pos_ % kHeaderRing;
        uint32_t at = ring_ + uint32_t(ring_pos_ % kHeaderRing);
        ring_pos_ += size;
        std::memcpy(guest_memory_.addresses.Map(at), p, n);
        return at;
    }

    // A header as it is now. The console's push buffer takes a texture's format and address, and a surface's or vertex
    // buffer's address, when they are set; the title points the same header elsewhere before the GPU gets there.
    uint32_t Header(uint32_t header) {
        if (!header) return 0;
        if (!ring_) ring_ = guest_memory_.AllocateScratch(kHeaderRing, 64);
        if (!ring_) throw std::bad_alloc();
        // vertex buffer, index buffer and palette headers are 12 bytes: reading 20 can run off the end of the heap
        const uint32_t type = guest_memory_.addresses.Read32(header) & 0x70000;  // 0 vertex, 0x10000 index, 0x30000 palette
        uint8_t now[kHeaderBytes] = {};
        std::memcpy(now, guest_memory_.addresses.Map(header), type < 0x20000 || type == 0x30000 ? 12 : kHeaderBytes);
        Recent<HeaderCopy>& r = recent_headers_[(header >> 3) & 63];
        HeaderCopy& c = r.key == header ? *r.value : headers_[header];
        r = {header, &c};
        if (c.made && !std::memcmp(c.bytes, now, kHeaderBytes) && ring_pos_ - c.made < kHeaderRing / 2) return c.at;
        c.at = Scratch(now, kHeaderBytes);
        c.made = ring_pos_;
        std::memcpy(c.bytes, now, kHeaderBytes);
        return c.at;
    }

    // The recorded draw carries these immutable views. Refusals use the normal
    // preflight so errors, source conversion and queue ordering stay intact.
    bool TryCaptureOwnedResources(const State& s, uint8_t sampled, CapturedNativeResources& out) const {
        const bool images = SupportsHostImages();
        const bool palettes = SupportsHostPalettes();
        for (unsigned remaining = sampled; remaining; remaining &= remaining - 1) {
            const auto stage = std::countr_zero(remaining);
            const auto& image = s.images[stage];
            if (ImageBound(image)) {
                if (!images || !ValidImage(image)) return false;
                out.images[stage] = image;
            }
            const auto& palette = s.palette_views[stage];
            if (palette.colours) {
                if (!palettes || !palette.count || palette.count > 256) return false;
                out.palettes[stage] = palette;
            }
        }
        return true;
    }

    // What changed since the last command, in pieces of at most 64 bytes: those in the blocks of State marked written
    // since, or with XBE_NO_STATE_DIRTY or XBE_STATE_VERIFY every piece. In order of offset either way.
    struct StateAppend {
        Batch* batch = nullptr;
        size_t commands, data, vertex, pixel, fixed;
    };

    void RollbackStateAppend(const StateAppend& append) noexcept {
        if (!append.batch) return;
        assert(append.batch == cur_);
        cur_->cmds.resize(append.commands);
        cur_->bytes.Truncate(append.data);
        cur_->vs.resize(append.vertex);
        cur_->ps.resize(append.pixel);
        cur_->fixed.resize(append.fixed);
        state_origin_ = nullptr;
        state_needs_resync_ = true;
    }

    void SendState(const State& s, bool host0 = false, bool owned_geometry = false,
                   const RecordedStateSnapshot* snapshot = nullptr, StateAppend* undo = nullptr,
                   GeometryAdmission* admission = nullptr) {
        TEMP_XBE_ZONE("Native queued draw-state capture");
        if(snapshot&&(&snapshot->Get()!=&s||snapshot->Published()))throw std::invalid_argument("Invalid recorded state snapshot publication");
        if(state_publication_epoch_==UINT64_MAX)throw std::overflow_error("Native state publication epoch exhausted");
        const bool initial_epoch_matches = snapshot && snapshot->Epoch() == state_publication_epoch_;
        const State* initial_origin = state_origin_;
        const bool previous_owned = owned_state_last_;
        // An attempted nested publication invalidates older snapshots even if
        // validation/allocation later throws. Failure leaves a full resync due.
        const auto publication_epoch = ++state_publication_epoch_;
        state_origin_=nullptr;owned_state_last_=true;
        if(s.scissor_count>8)throw std::invalid_argument("Native scissor count exceeds eight regions");
        const bool source_tables=inner_->UsesSourceStateTables();
        if(!source_tables)ValidateNativeDrawPrograms(s);
        if(s.fixed_pixel&&!SupportsHostFixedPixels())throw std::logic_error("Inner backend lacks native fixed pixel stages");
        if(HasNativePixelCombiner(s)&&!ValidPixelTextureModes(s.pixel_texture))
            throw std::invalid_argument("Invalid native pixel texture operations");
        if(HasNativePixelCombiner(s)&&!SupportsHostPixelCombiners())
            throw std::logic_error("Inner backend lacks native pixel combiners");
        if(HasNativeVertexLayout(s)&&!SupportsHostVertexLayouts())
            throw std::logic_error("Inner backend lacks native vertex layouts");
        if(HasNativeVertexProgram(s)&&!SupportsHostVertexPrograms())
            throw std::logic_error("Inner backend lacks native vertex programs");
        ValidateSurface(s.rt);ValidateSurface(s.zs);
        const uint8_t sampled=source_tables?15:inner_->SampledImageStages(s);
        if(sampled&~15u)throw std::invalid_argument("Invalid queued sampled image stage mask");
        std::optional<CapturedNativeResources> owned_resources;
        if (snapshot && owned_geometry && !source_tables && !s.rt.header && !s.zs.header &&
            !(s.textures[0] | s.textures[1] | s.textures[2] | s.textures[3] |
              s.palettes[0] | s.palettes[1] | s.palettes[2] | s.palettes[3]) &&
            !TryCaptureOwnedResources(s, sampled, owned_resources.emplace())) {
            owned_resources.reset();
        }
        bool explicit_images = false, convert_images = false, image_support = false;
        bool explicit_palettes = false, convert_palettes = false, palette_support = false;
        if (!owned_resources) {
            auto required_stage=[&](auto&& bound){for(unsigned i=0;i<4;++i)if((sampled>>i&1)&&bound(i))return true;return false;};
            explicit_images=required_stage([&](unsigned i){return ImageBound(s.images[i]);});
            convert_images=image_source_ && required_stage([&](unsigned i){return s.textures[i]!=0;});
            image_support=(explicit_images || convert_images) && SupportsHostImages();
            if(explicit_images){
                if(!image_support)throw std::logic_error("Inner backend lacks native images");
                for(unsigned i=0;i<4;++i)if((sampled>>i&1)&&ImageBound(s.images[i])&&!ValidImage(s.images[i]))throw std::invalid_argument("Invalid native image description");
            }
            // Reject unsupported/invalid native inputs before consuming dirty marks
            // or appending any state deltas to the pending command batch.
            explicit_palettes=required_stage([&](unsigned i){return s.palette_views[i].colours!=nullptr;});
            convert_palettes=palette_source_ && required_stage([&](unsigned i){return s.palettes[i]!=0;});
            palette_support = (explicit_palettes || convert_palettes) && SupportsHostPalettes();
            if (explicit_palettes) {
                if (!palette_support) throw std::logic_error("Inner backend lacks native palettes");
                for(unsigned i=0;i<4;++i)if((sampled>>i&1)&&s.palette_views[i].colours&&(!s.palette_views[i].count||s.palette_views[i].count>256))
                    throw std::invalid_argument("Invalid native palette span");
            }
        }
        if (owned_resources) {
            const bool supported = SupportsHostSurfaceTargets();
            ValidateNativeSurface(s.rt, supported);
            ValidateNativeSurface(s.zs, supported, true);
        }
        const auto capture_target = [&](const Surface& target, bool depth) -> Surface {
            if (source_tables || owned_resources) return {};
            if (target.header) return CaptureSurface(target, depth);
            // The native route is already selected. No source adapter is
            // needed for a fully described binding.
            ValidateNativeSurface(target, SupportsHostSurfaceTargets(), depth);
            return target;
        };
        const Surface captured_rt = capture_target(s.rt, false);
        const Surface captured_zs = capture_target(s.zs, true);
        const Surface& required_rt = owned_resources ? s.rt : captured_rt;
        const Surface& required_zs = owned_resources ? s.zs : captured_zs;
        std::optional<decltype(s.streams)> required_streams;
        if (!source_tables && !owned_geometry)
            required_streams.emplace(CaptureNativeStreams(s, stream_source_.get(), SupportsHostStreams(), host0));
        const auto required = owned_resources ? *owned_resources :
            source_tables ? CapturedNativeResources{} :
            CaptureNativeResources(s, image_source_.get(), palette_source_.get(),
                                   SupportsHostImages(), SupportsHostPalettes(), sampled);
        struct SourceBindings {
            std::array<uint32_t,4> textures{}, palettes{};
            decltype(s.images) images{};
            decltype(s.palette_views) palette_views{};
            decltype(s.streams) streams{};
            Surface rt{}, zs{};
        };
        std::optional<SourceBindings> source;
        bool source_images_sent = false, source_palettes_sent = false;
        const bool capture_images = explicit_images || (convert_images && image_support);
        const bool capture_palettes = explicit_palettes || (convert_palettes && palette_support);
        if (source_tables) {
            auto& [textures, palettes, images, palette_views, streams, rt, zs] = source.emplace();
            if (!capture_images){
                for(size_t i=0;i<4;++i)textures[i]=Header(s.textures[i]);
            }else{
                images=s.images;uint32_t prepared=0;
                for(size_t i=0;i<4;++i){
                    if(!ImageBound(images[i])){images[i]={};if(s.textures[i]&&convert_images&&image_support)images[i]=image_source_->Capture(s.textures[i]);
                        if(!ImageBound(images[i]))textures[i]=Header(s.textures[i]);}
                    prepared+=ImageBound(images[i]);
                }
                source_images_sent = prepared != 0;
            }
            if (!capture_palettes) {
                // Ordinary unpaletted draws and the reference path retain the old
                // header work. Do not compare/copy96 unused native bytes per draw.
                for (size_t i=0;i<4;++i) palettes[i]=Header(s.palettes[i]);
            } else {
                palette_views=s.palette_views;
                uint32_t prepared=0;
                for (size_t i=0;i<4;++i) {
                    if (!palette_views[i].colours) {
                        palette_views[i]={};
                        if (s.palettes[i] && convert_palettes && palette_support)
                            palette_views[i]=palette_source_->Capture(s.palettes[i]);
                        if (!palette_views[i].colours) palettes[i]=Header(s.palettes[i]);
                    }
                    prepared+=palette_views[i].colours!=nullptr;
                }
                source_palettes_sent = prepared != 0;
                if (prepared && diag::Perf())g_perf_native_palettes+=prepared;
            }
            if (!owned_geometry) {
                streams = s.streams;
                const bool convert = SupportsHostStreams();
                uint16_t large_offsets = 0;
                if (convert && UsesVertexLayout(s) && s.vs) {
                    auto large = [&](const auto& inputs){
                        for(const auto& in:inputs)
                            if(in.stream>=0&&in.stream<16&&in.offset>=0x10000)large_offsets|=uint16_t(1u<<in.stream);
                    };
                    if(HasNativeVertexLayout(s))large(s.vs->native_layout->Description().inputs);
                    else large(s.vs->inputs);
                }
                uint32_t native = 0, fallback = 0;
                for (size_t i = 0; i < streams.size(); ++i) {
                    auto& st = streams[i];
                    if (host0 && i == 0) {
                        st.vb = 0;
                        st.data = nullptr;
                    } else if (st.data) {
                        st.vb = 0; // already a borrowed native binding
                        ++native;
                    } else if (st.vb && convert) {
                        const uint32_t va = guest_memory_.addresses.ResolvePhysical(guest_memory_.addresses.Read32(st.vb + 4));
                        // Converted legacy input adds element offsets in uint32 guest
                        // address space. Keep that path for wrap-prone/large layouts;
                        // ordinary native pointer arithmetic must not change its result.
                        if (va <= UINT32_MAX - 0x10000 && !(large_offsets & (1u << i))) {
                            st.data = static_cast<const uint8_t*>(guest_memory_.addresses.Map(va));
                            st.vb = 0;
                            ++native;
                        } else {
                            st.vb = Header(st.vb);
                            ++fallback;
                        }
                    } else {
                        st.vb = Header(st.vb);
                    }
                }
                if (diag::Perf()) {
                    g_perf_native_streams += native;
                    g_perf_stream_fallbacks += fallback;
                }
            }
            rt = CaptureSurface(s.rt);
            zs = CaptureSurface(s.zs);
        }
        // Source capture can publish other draws or retire a completed batch.
        // Price this draw after capture, before appending state, because making
        // room in the geometry queue can itself submit the current batch.
        if (admission) PrepareGeometryAdmission(*admission);
        // Collect deltas against the resulting state after every capture returns.
        const bool reentered = state_publication_epoch_ != publication_epoch;
        const bool epoch_matches = initial_epoch_matches && !reentered;
        const bool snapshot_delta = epoch_matches && snapshot->Source() == initial_origin;
        if (reentered) {
            state_origin_ = nullptr;
            owned_state_last_ = true;
        }
        const uint8_t* now = reinterpret_cast<const uint8_t*>(&s);
        const uint8_t* sent = reinterpret_cast<const uint8_t*>(&sent_);
        Cmd c{Op::State};
        // A run can join adjacent selected bytes from the same state object.
        // Skipped pieces and captured resource bindings keep their boundaries.
        std::array<temp_recomp::QueuedStateRun, State::kDirtyWords * 128> changed;
        size_t changed_count = 0, changed_bytes = 0, merged_headers = 0;
        const bool recover = state_needs_resync_;
        auto state_delta=[&](uint32_t i){
            const auto&p=pieces_[i];if(!recover&&Same(sent+p.off,now+p.off,p.len))return;
            changed_bytes += p.len;
            if (merge_state_runs_ && changed_count && changed[changed_count - 1].Extend(p.off, p.len)) {
                ++merged_headers;
                return;
            }
            if(changed_count==changed.size())throw std::length_error("Native state delta piece bound");
            changed[changed_count++] = {p.off, p.len};
            changed_bytes += sizeof(uint32_t) * 2;
        };
        // a word at a time, with an exchange: a mark made after its word is taken stays for the next command
        std::array<uint64_t, State::kDirtyWords> marks;
        const bool full_snapshot = owned_geometry && (!snapshot_delta || source_tables);
        const bool follows_snapshot = !owned_geometry && (previous_owned || reentered);
        if (full_snapshot) {
            // Ordinary copied/foreign/stale snapshots retain the full comparison.
            marks.fill(~uint64_t(0));
        }else for (size_t w = 0; w < marks.size(); w++)
            marks[w] = s.dirty.words[w].load(std::memory_order_relaxed)
                           ? s.dirty.words[w].exchange(0, std::memory_order_acquire)
                           : 0;
        if(!owned_geometry){const auto pending=RecordedStateSnapshot::PendingMarks(s);for(size_t i=0;i<marks.size();++i)marks[i]|=pending[i];}
        // A snapshot can override scalar inputs (for example base vertex).
        // Resend source state after any owned draw before trusting its marks.
        if (follows_snapshot) marks.fill(~uint64_t(0));
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        producer_marks_=marks;
#endif
        // Native consumers do not receive source tables. Explicit reference
        // consumers can opt in; switching back resends tables even if their
        // marks were consumed by a previous native draw. Never force adjacent
        // native fields merely because they share a dirty block with a table.
        const bool resync=source_tables && !source_tables_sent_;
        if (all_ || resync || recover) {
            for (uint32_t i = 0; i < pieces_.size(); i++) {
                const auto& p = pieces_[i];
                const bool source=p.source_table,force=source&&resync;
                if(source&&!source_tables)continue;
                size_t b = p.off / State::kBlock;
                const bool marked=marks[b/64]>>(b%64)&1;
                if(!all_&&!force&&!marked&&!recover)continue;
                if (verify_ && !force && !marked && !recover) Unmarked(i, now);
                state_delta(i);
            }
        } else if (full_snapshot || follows_snapshot) {
            // The full comparison already covers every published piece.
            for (uint32_t i = 0; i < pieces_.size(); ++i)
                if (source_tables || !pieces_[i].source_table)
                    state_delta(i);
        } else {
            const auto& blocks = source_tables ? published_blocks_ : native_blocks_;
            for (size_t w = 0; w < marks.size(); ++w)
                for (uint64_t bits = marks[w] & blocks[w]; bits; bits &= bits - 1) {
                    const auto [from, end] = block_pieces_[w * 64 + size_t(std::countr_zero(bits))];
                    for (uint32_t i = from; i < end; ++i)
                        if (source_tables || !pieces_[i].source_table)
                            state_delta(i);
                }
        }
        // Native captures already own all the values needed by this command.
        // Append changed scalar pieces and resource bindings in one wire span.
        struct ResourceDelta {
            uint32_t offset, size;
            const void* value;
        };
        // Each four-view array has at most two disjoint changed runs.
        std::array<ResourceDelta, 9> resources;
        unsigned resource_count = 0;
        const auto push = [&](const void* field, const void* value, size_t size) {
            resources[resource_count++] = {uint32_t(At(sent_, field)), uint32_t(size), value};
            changed_bytes += 8 + size;
        };
        const auto add = [&](const auto& field, const auto& value) {
            static_assert(sizeof(field) == sizeof(value));
            if (recover || !Same(reinterpret_cast<const uint8_t*>(&field),
                                 reinterpret_cast<const uint8_t*>(&value), sizeof(field)))
                push(&field, &value, sizeof(field));
        };
        if (!source_tables) {
            const auto add_views = [&](const auto& field, const auto& value) {
                // State-capture consumers observe dirty blocks, not just bytes.
                // Keep the original conservative block notifications there.
                if (capture_state_ || recover) {
                    add(field, value);
                    return;
                }
                temp_recomp::ForChangedQueuedViews(field, value, Same, push);
            };
            static constexpr std::array<uint32_t,4> empty_headers{};
            static constexpr decltype(s.streams) empty_streams{};
            add(sent_.textures, empty_headers);
            add_views(sent_.images, required.images);
            add(sent_.palettes, empty_headers);
            add_views(sent_.palette_views, required.palettes);
            if (!owned_geometry) add(sent_.streams, *required_streams);
            else if (recover || !snapshot_delta || !previous_owned || state_publication_epoch_ != publication_epoch)
                add(sent_.streams, empty_streams);
            add(sent_.rt, required_rt);
            add(sent_.zs, required_zs);
        } else {
            const auto& [textures, palettes, images, palette_views, streams, rt, zs] = *source;
            add(sent_.textures, textures);
            if (recover || capture_images || native_images_sent_) add(sent_.images, images);
            add(sent_.palettes, palettes);
            if (recover || capture_palettes || native_palettes_sent_) add(sent_.palette_views, palette_views);
            if (recover || !owned_geometry || !snapshot_delta || !previous_owned) add(sent_.streams, streams);
            add(sent_.rt, rt);
            add(sent_.zs, zs);
        }
        const bool vertex_changed = recover || s.vs.get() != sent_.vs.get();
        const bool pixel_changed = recover || s.ps.get() != sent_.ps.get();
        const bool fixed_changed = recover || s.fixed_pixel.get() != sent_.fixed_pixel.get();
        const bool publishes = changed_bytes || vertex_changed || pixel_changed || fixed_changed;
        if (publishes) {
            auto& batch = *cur_;
            if (undo) *undo = {&batch, batch.cmds.size(), batch.bytes.size(),
                               batch.vs.size(), batch.ps.size(), batch.fixed.size()};
            c.data = uint32_t(batch.bytes.size());
            c.size = uint32_t(changed_bytes);
            temp_recomp::AppendQueuedState([&] {
                if (vertex_changed) {
                    c.SetVertexShaderIndex(int32_t(batch.vs.size()));
                    batch.vs.push_back(s.vs);
                }
                if (pixel_changed) {
                    c.SetPixelShaderIndex(int32_t(batch.ps.size()));
                    batch.ps.push_back(s.ps);
                }
                if (fixed_changed) {
                    c.a = uint32_t(batch.fixed.size()) + 1;
                    batch.fixed.push_back(s.fixed_pixel);
                }
                batch.cmds.push_back(c);
                if (changed_bytes) batch.bytes.Append(changed_bytes, 1, [&](uint8_t* payload) {
                    auto write = [&](uint32_t offset, uint32_t size, const void* value) {
                        const uint32_t header[2] = {offset, size};
                        std::memcpy(payload, header, sizeof(header));
                        std::memcpy(payload + sizeof(header), value, size);
                        std::memcpy(reinterpret_cast<uint8_t*>(&sent_) + offset, payload + sizeof(header), size);
                        payload += sizeof(header) + size;
                    };
                    for (size_t n = 0; n < changed_count; ++n) {
                        const auto& run = changed[n];
                        write(run.offset, run.size, now + run.offset);
                    }
                    for (unsigned n = 0; n < resource_count; ++n) {
                        const auto& delta = resources[n];
                        write(delta.offset, delta.size, delta.value);
                    }
                });
            }, batch.cmds, batch.vs, batch.ps, batch.fixed);
            if (heap_observation_frames_[0]) {
                queued_state_bytes_.fetch_add(changed_bytes, std::memory_order_relaxed);
                merged_state_headers_.fetch_add(merged_headers, std::memory_order_relaxed);
            }
            if (vertex_changed) sent_.vs = s.vs;
            if (pixel_changed) sent_.ps = s.ps;
            if (fixed_changed) sent_.fixed_pixel = s.fixed_pixel;
        }
        state_needs_resync_ = false;
        source_tables_sent_ = source_tables;
        if (!source_tables) {
            native_images_sent_ = std::any_of(required.images.begin(), required.images.end(), ImageBound);
            unsigned palettes = 0;
            for (const auto& view : required.palettes) palettes += view.colours != nullptr;
            native_palettes_sent_ = palettes != 0;
            if (diag::Perf()) {
                if (palettes) g_perf_native_palettes += palettes;
                if (!owned_geometry) {
                    unsigned streams = 0;
                    for (const auto& stream : *required_streams) streams += stream.data != nullptr;
                    g_perf_native_streams += streams;
                }
            }
        } else {
            native_images_sent_ = source_images_sent;
            native_palettes_sent_ = source_palettes_sent;
        }
        state_origin_=snapshot?(epoch_matches?snapshot->Source():nullptr):owned_geometry?nullptr:&s;
        owned_state_last_=owned_geometry;
    }

    // XBE_STATE_VERIFY: a piece no mark covered differs from what was sent, so a writer of State did not mark it. Named
    // once per piece, the first kUnmarkedLogs, at the level every build writes.
    void Unmarked(uint32_t i, const uint8_t* now) {
        const auto& p = pieces_[i];
        const uint8_t* sent = reinterpret_cast<const uint8_t*>(&sent_);
        if (reported_[i] || unmarked_ >= kUnmarkedLogs || Same(sent + p.off, now + p.off, p.len)) return;
        reported_[i] = 1;
        unmarked_++;
        size_t at = p.off;
        while (sent[at] == now[at]) at++;
        at &= ~size_t(3);  // pieces are whole dwords
        uint32_t was, is;
        std::memcpy(&was, sent + at, 4);
        std::memcpy(&is, now + at, 4);
        LOGR("render thread: state bytes %zu-%zu changed with no mark, the dword at byte %zu %08X -> %08X",
             size_t(p.off), size_t(p.off) + p.len - 1, at, was, is);
    }

    // resources by guest header: the batch that last read them
    uint64_t* ResourceUseSlot(uint32_t header, bool* inserted = nullptr) {
        if (!header) return nullptr;
        auto& recent = recent_uses_[(header >> 3) & 63];
        if (recent.key != header) {
            auto [position, created] = last_use_.try_emplace(header, 0);
            recent = {header, &position->second};
            if (inserted) *inserted = created;
        }
        return recent.value;
    }
    void Use(uint32_t header) {
        if (auto* slot = ResourceUseSlot(header)) *slot = cur_->id;
    }

    void DropResourceUseSlot(uint32_t header) noexcept {
        auto& recent = recent_uses_[(header >> 3) & 63];
        if (recent.key == header) recent = {};
        last_use_.erase(header);
    }
    void RecordHostCopy(const Surface&src,const Surface&dst,CopyRegions regions,bool byte_metadata=false){
        if(!(byte_metadata?ValidCopyRegions(regions):ValidHostCopyRegions(regions)))throw std::invalid_argument("Invalid native copy regions");
        const size_t bytes=regions.rects.size_bytes()+regions.points.size_bytes();
        const auto needs_storage = [](const Surface& surface) {
            return SurfaceStorageBound(surface.storage) || SurfaceMirrorBound(surface.storage) ||
                   surface.storage.depth_format != SurfaceDepthFormat::Fixed;
        };
        const size_t storage = 2 * sizeof(RecordedSurface) +
            (size_t(needs_storage(src)) + size_t(needs_storage(dst))) * (sizeof(SurfaceStorage) + alignof(SurfaceStorage) - 1);
        if(cur_->bytes.size()>UINT32_MAX-alignof(CopyRect)||storage>UINT32_MAX-alignof(CopyRect)-cur_->bytes.size()||bytes>UINT32_MAX-alignof(CopyRect)-cur_->bytes.size()-storage)throw std::length_error("Native copy metadata exceeds batch offset range");
        temp_recomp::QueuedSurfaceCopyOwner owner;
        const auto retain = temp_recomp::retain_queued_surface_copy.load(std::memory_order_acquire);
        if (retain && temp_recomp::CanCopySurfaceStorage(src.storage, dst.storage)) {
            owner = retain({src.storage.image.identity, temp_recomp::SurfaceReadView(src.storage).bytes},
                           {dst.storage.image.identity, temp_recomp::SurfaceWriteView(dst.storage).bytes});
        }
        Cmd c{Op::HostCopy};c.s1=RecordQueuedSurface(src);c.s2=RecordQueuedSurface(dst);c.a=uint32_t(regions.rects.size());c.b=uint32_t(regions.points.size());c.size=regions.behavior;
        // Metadata is copied once into existing batch storage, with typed alignment.
        cur_->bytes.Align(alignof(CopyRect));
        if(c.a)c.c=Put(regions.rects.data(),regions.rects.size_bytes());
        if(c.b)c.d=Put(regions.points.data(),regions.points.size_bytes());
        if (!owner) {
            cur_->cmds.push_back(c);
            return;
        }
        auto& owners = cur_->surface_copy_owners;
        if (owners.size() == UINT32_MAX) throw std::length_error("Too many queued surface copies");
        owners.push_back(std::move(owner));
        c.data = uint32_t(owners.size());
        try {
            cur_->cmds.push_back(c);
        } catch (...) {
            owners.pop_back();
            throw;
        }
    }
    RecordedSurface RecordSurface(const Surface&s){
        RecordedSurface out{s.header,s.data,s.format,s.size,s.native,0};
        if(SurfaceStorageBound(s.storage)||SurfaceMirrorBound(s.storage)||s.storage.depth_format!=SurfaceDepthFormat::Fixed){
            if(cur_->bytes.size()>UINT32_MAX-alignof(SurfaceStorage)-sizeof(SurfaceStorage))throw std::length_error("Surface storage metadata exceeds batch offset range");
            cur_->bytes.Align(alignof(SurfaceStorage));out.storage=Put(&s.storage,sizeof(s.storage))+1;
        }
        return out;
    }
    static Surface ReadSurface(const Batch&batch,const RecordedSurface&s){
        Surface out{s.header,s.data,s.format,s.size,s.native};
        if(s.storage)std::memcpy(&out.storage,batch.bytes.data()+s.storage-1,sizeof(out.storage));
        return out;
    }
    uint32_t RecordQueuedSurface(const Surface& surface) {
        return cur_->bytes.Store(RecordSurface(surface));
    }
    static Surface ReadSurface(const Batch& batch, uint32_t offset) {
        return ReadSurface(batch, batch.bytes.Load<RecordedSurface>(offset));
    }
    void ValidateSurface(const Surface&s)const {
        if(!SurfaceDescribed(s.native))return;
        if(!SupportsHostSurfaceTargets())throw std::logic_error("Inner backend lacks native surface targets");
        if(!ValidSurfaceDescription(s.native))throw std::invalid_argument("Invalid native surface dimensions");
    }
    Surface CaptureSurface(const Surface&s,bool depth=false){
        if(SurfaceMemoryless(s))return {};
        if(!inner_->UsesSourceStateTables()){
            Surface captured=s;
            if(s.header&&(!surface_source_||!SupportsHostSurfaceTargets()||!surface_source_->CaptureRequired(s,captured)))
                throw std::invalid_argument("Native surface capture failed;source fallback is unavailable");
            ValidateNativeSurface(captured,SupportsHostSurfaceTargets(),depth);return captured;
        }
        Surface captured=s;captured.header=Header(s.header);
        if(!SurfaceDescribed(s.native)&&s.header&&surface_source_&&SupportsHostSurfaceTargets())captured.native=surface_source_->Capture(s,captured);
        if(SurfaceDescribed(captured.native)&&!ValidSurfaceDescription(captured.native))throw std::invalid_argument("Invalid captured surface dimensions");
        return captured;
    }
    std::optional<uint32_t> WrittenAddress(const Surface& s) const {
        if (SurfaceMemoryless(s)) return std::nullopt;
        if (SurfaceDescribed(s.native)) return s.native.identity;
        if (s.header) return guest_memory_.addresses.ResolvePhysical(s.data);
        return std::nullopt;
    }
    void Written(const Surface& s) {
        if (const auto address = WrittenAddress(s)) written_.Mark(*address);
    }

    uint64_t Submit(bool publishes_work_marker = false) {
        return SubmitPrepared([]() noexcept {}, publishes_work_marker);
    }

    template<class Commit>
    uint64_t SubmitPrepared(Commit commit, bool publishes_work_marker = false) {
        static_assert(noexcept(commit()));
        uint64_t id = cur_->id;
        bool had_geometry, wake_renderer;
        {
            std::lock_guard lock(m_);
            if(failure_)std::rethrow_exception(failure_);
            // Secure a replacement before publishing. Linking the current
            // batch and returning retired batches require no allocation.
            Batch* spare = free_.PopFront();
            if (!spare) spare = new Batch();
            wake_renderer = queue_.Empty();
            if (cur_->producer_range && !cur_->producer_range->Publish()) {
                free_.PushFront(spare);
                throw std::logic_error("Could not publish a queued geometry page");
            }
            // All fallible submission checks precede the final command append.
            commit();
            had_geometry = !cur_->geometries.empty();
            queue_.PushBack(cur_);
            if (publishes_work_marker && defer_visibility_at_marker_)
                published_work_marker_.store(id, std::memory_order_release);
            cur_ = spare;
            cur_->id = ++next_id_;
        }
        if (wake_renderer) cv_.notify_one();
        if (vertex_hints_.Enabled())
            vertex_hints_.AfterSubmission(inner_->QueuedVertexShaderGeneration(), had_geometry);
        return id;
    }

    void Wait(uint64_t id, WaitFor kind, const char* why) {
        if (!id || done_.load() >= id) return;
        TEMP_XBE_ZONE("Native title render wait");
        if(why){TEMP_XBE_ZONE_TEXT(why,std::strlen(why));}
        if (id >= cur_->id) id = Submit();
        const bool profile = diag::Perf();
        const auto started = profile ? Clock::now() : Clock::time_point{};
        {
            std::unique_lock lock(m_);
            {
                const guest_execution::Park parked;
                done_cv_.wait(lock, [&] {
                    if (failure_ || done_.load() >= id) return true;
                    // Woken waiters still waiting for later batches publish
                    // their targets again before going back to sleep.
                    earliest_batch_wait_ = std::min(earliest_batch_wait_, id);
                    return false;
                });
            }
            if(failure_)std::rethrow_exception(failure_);
        }
        if (profile) {
            const auto ns = Ns(started);
            g_perf_wait_ns += ns;
            g_perf_wait_kind_ns[size_t(kind)] += ns;
            if (why) {
                g_perf_waits++;
                LOG_FIRST(32, "render thread: the title waited %.2f ms for a %s", ns / 1e6, why);
            }
        }
    }

    Batch* TakeReadyBatch() noexcept {
        // The worker holds m_. This charge belongs to the batch after done_.
        auto* batch = queue_.PopFront();
        active_geometry_private_bytes_ = batch ? batch->geometry_private_bytes : 0;
        return batch;
    }

    void Run() {
        const temp_recomp::ScopedQueuedBank bank_scope(&state_.vsc);
        inner_->BindGeometryRendererThread();
        using SetDescription = HRESULT(WINAPI*)(HANDLE, PCWSTR);
        if (auto set = reinterpret_cast<SetDescription>(
                reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"))))
            set(GetCurrentThread(), L"render");
        Batch* b = nullptr;
        for (;;) {
            if (!b) {
                std::unique_lock lock(m_);
                {
                    TEMP_XBE_ZONE("Native renderer queue wait");
                    cv_.wait(lock, [&] { return stop_ || !queue_.Empty(); });
                }
                b = TakeReadyBatch();
                if (!b) break;
            }
            TEMP_XBE_ZONE("Native renderer batch");
            try {
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
                // Borrowed geometry and surfaces are read on this worker.
                const auto execution = [] {
                    TEMP_XBE_ZONE("Native renderer guest execution admission");
                    return guest_execution::Enter();
                }();
#endif
                for (const Cmd& c : b->cmds) Execute(*b, c);
            }
            catch (...) {
                // Never strand a producer or terminate the process from the
                // render worker. Stop this queue; no later GPU work may pass
                // a canceled/failed callback boundary. Retain queued storage
                // until the backend is destroyed, as for ordinary completion.
                const auto error = std::current_exception();
                BatchChain pending;
                bool shutdown_canceled=false;
                try{std::rethrow_exception(error);}
                catch(const temp_recomp::ShutdownCancellation&){shutdown_canceled=temp_recomp::ShutdownRequested();}
                catch(...){}
                {std::lock_guard lock(m_);failure_=error;pending.Swap(queue_);stop_=true;}
                auto fail=[&](Batch*batch){
                    batch->surface_copy_owners.clear();
                    for(const auto&marker:batch->completions)marker.Complete(false);
                    // Cancellation may release actual source-allocation owners.
                    // Never do it under the graphics queue mutex.
                    for(const auto&request:batch->visibility){
                        request->owned.Fail(error);
                        if(request->observation&&request->observation->delivery)request->observation->delivery->Fail(error);
                    }
                };
                fail(b);
                for (auto* batch = pending.Front(); batch; batch = batch->queue_next) fail(batch);
                if(shutdown_canceled){
                    try{inner_->StopCompletionRetirement();}
                    catch(...){std::lock_guard lock(m_);failure_=std::current_exception();}
                }
                {
                    std::lock_guard lock(m_);
                    active_geometry_private_bytes_ = 0;
                    free_.PushFront(b);
                    while (auto* batch = pending.PopFront()) free_.PushFront(batch);
                    exited_ = true;
                }
                done_cv_.notify_all();return;
            }
            uint64_t id = b->id;
#if defined(TEMP_RECOMP_QUEUE_RETIREMENT_DIAGNOSTICS) && TEMP_RECOMP_QUEUE_RETIREMENT_DIAGNOSTICS
            const auto retirement_started=measure_retirement_?Clock::now():Clock::time_point{};
#endif
            {
            TEMP_XBE_ZONE("Native render batch storage retirement");
            b->cmds.clear();
            b->embedded_updates = 0;
            b->bytes.clear();
            b->vs.clear();
            b->ps.clear();
            b->fixed.clear();
            b->geometries.clear();
            b->transfers.clear();
            b->geometry_readbacks.clear();
            b->statuses.clear();
            b->progress.clear();
            b->device_fences.clear();
            b->work_markers.clear();
            b->visibility.clear();
            b->completions.clear();
            b->surface_copy_owners.clear();
            }
#if defined(TEMP_RECOMP_QUEUE_RETIREMENT_DIAGNOSTICS) && TEMP_RECOMP_QUEUE_RETIREMENT_DIAGNOSTICS
            if(measure_retirement_){retired_storage_ns_+=Ns(retirement_started);++retired_storage_batches_;}
#endif
            bool wake_waiters;
            {
                std::lock_guard lock(m_);
                b->producer_range.reset();
                b->producer_tried = false;
                geometry_retired_private_ += std::exchange(b->geometry_private_bytes, size_t{});
                free_.PushFront(b);
                done_.store(id);
                wake_waiters = id >= earliest_batch_wait_;
                if (wake_waiters) earliest_batch_wait_ = UINT64_MAX;
                // A ready successor can leave the FIFO while completion
                // already owns the mutex. Execution and wakes stay outside.
                b = TakeReadyBatch();
            }
            if (wake_waiters) done_cv_.notify_all();
        }
        std::lock_guard lock(m_);
        exited_ = true;
        done_cv_.notify_all();
    }

#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    std::vector<uint8_t>CommandMetadata(const Batch&b,const Cmd&c)noexcept{
        if(!consumer_trace_||!consumer_trace_->SessionActive())return {};
        try{
            using Writer=temp_recomp::archive_detail::Writer;Writer w(65536);uint32_t kind=0;
            switch(c.op){case Op::Gamma:kind=1;break;case Op::HostCopy:kind=2;break;case Op::Copy:kind=3;break;case Op::State:kind=4;break;case Op::Geometry:kind=5;break;case Op::TargetTransfer:kind=6;break;case Op::Completion:kind=7;break;default:break;}
            const bool shader_state = c.op == Op::State || c.op == Op::Geometry;
            const uint32_t shader_flags = shader_state
                ? (c.VertexShaderIndex() >= 0 ? 1u : 0u) | (c.PixelShaderIndex() >= 0 ? 2u : 0u)
                : 0;
            w(uint32_t(c.op==Op::Completion?2:1),c.a,c.b,c.c,c.d,std::bit_cast<uint32_t>(c.f),c.size,shader_flags,kind);
            auto bytes=[&](uint32_t offset,size_t n){if(offset>b.bytes.size()||n>b.bytes.size()-offset)throw std::runtime_error("Command observation exceeds copied bytes");return std::span<const uint8_t>(n?b.bytes.data()+offset:nullptr,n);};
            auto surface=[&](uint32_t offset){const auto v=ReadSurface(b,offset);w(v.header,v.data,v.format,v.size,v.native.identity,v.native.width,v.native.height,v.native.resource,uint32_t((SurfaceStorageBound(v.storage)?1:0)|(SurfaceMirrorBound(v.storage)?2:0)));};
            if(c.op==Op::Gamma)w.Raw(bytes(c.data,768));
            else if(c.op==Op::HostCopy||c.op==Op::Copy){
                surface(c.s1);surface(c.s2);const uint32_t rects=c.op==Op::HostCopy?c.a:(c.b?c.a:0),points=c.op==Op::HostCopy?c.b:(c.c?c.a:0);w(rects,points,c.op==Op::HostCopy?c.size:0u);
                if(uint64_t(rects)*16+uint64_t(points)*8>65536)throw std::length_error("Copy metadata observation cap");
                for(uint32_t i=0;i<rects;++i){CopyRect r;if(c.op==Op::HostCopy)std::memcpy(&r,bytes(c.c+size_t(i)*16,16).data(),16);else std::memcpy(&r,guest_memory_.addresses.Map(c.b+size_t(i)*16),16);w(r);}
                for(uint32_t i=0;i<points;++i){CopyPoint p;if(c.op==Op::HostCopy)std::memcpy(&p,bytes(c.d+size_t(i)*8,8).data(),8);else std::memcpy(&p,guest_memory_.addresses.Map(c.c+size_t(i)*8),8);w(p);}
            }else if(c.op==Op::State){
                auto payload=bytes(c.data,c.size);std::vector<std::array<uint32_t,2>>ranges;size_t at=0;while(at<payload.size()){if(payload.size()-at<8)throw std::runtime_error("Short state delta observation");std::array<uint32_t,2>head;std::memcpy(head.data(),payload.data()+at,8);if(head[1]>payload.size()-at-8||uint64_t(head[0])+head[1]>sizeof(State))throw std::runtime_error("Invalid state delta observation");ranges.push_back(head);at+=8+head[1];}w(ranges);
            }else if(c.op==Op::Present)surface(c.s1);
            else if(c.op==Op::Geometry){const auto&g=b.geometries.at(c.a);w(uint64_t(g->Bytes()),g->View().vertex_count,g->View().buffer_count);}
            else if(c.op==Op::TargetTransfer){surface(c.s1);const auto&r=*b.transfers.at(c.a);w(uint64_t(r.limit),bool(r.snapshot));if(r.snapshot){w(r.snapshot->Description());w(uint64_t(r.snapshot->Plane(0).size()),uint64_t(r.snapshot->Plane(1).size()));}}
            else if(c.op==Op::Completion){const auto&marker=b.completions.at(c.a);w(uint64_t(marker.ticket),consumer_trace_->CompletionSinkIdentity(marker.sink),bool(marker.sink->SupportsAcknowledgement()));}
            return std::move(w.bytes);
        }catch(...){consumer_trace_->Finish(2);return {};}
    }
#endif
    void ApplyState(const Batch& batch, const uint8_t* payload, uint32_t size,
                    int32_t vertex, int32_t pixel, uint32_t fixed) {
#ifdef TEMP_RECOMP_TRACY
        // Sample this per-draw path only during a trace.
        static thread_local uint32_t state_samples = 0;
        ZoneNamedN(state_application, "Native queued state application sample",
                   TracyIsConnected && (++state_samples % 16 == 0));
#endif
        StateChanges changes;
        if (capture_state_) changes.fill(0);
        bool changed_bank = false;
        temp_recomp::ApplyQueuedStateDelta(
            {reinterpret_cast<uint8_t*>(&state_), sizeof(state_)}, {payload, size},
            [&](uint32_t offset, uint32_t bytes) {
                changed_bank |= temp_recomp::ScopedQueuedBank::Intersects(
                    offsetof(State, vsc), sizeof(State::vsc), offset, bytes);
                if (capture_state_)
                    for (size_t bit = offset / State::kBlock;
                         bit <= (size_t(offset) + bytes - 1) / State::kBlock; ++bit)
                        changes[bit / 64] |= uint64_t(1) << (bit % 64);
            });
        if (changed_bank) temp_recomp::ScopedQueuedBank::Invalidate(&state_.vsc);
        if (vertex >= 0) state_.vs = batch.vs[size_t(vertex)];
        if (pixel >= 0) state_.ps = batch.ps[size_t(pixel)];
        if (fixed) state_.fixed_pixel = batch.fixed[size_t(fixed - 1)];
        if (capture_state_) inner_->StateCaptured(state_, changes);
    }
    void Execute(const Batch& b, const Cmd& c) {
        if(c.op==Op::GeometryReadback){auto&r=*b.geometry_readbacks.at(c.a);try{
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(consumer_trace_&&consumer_trace_->SessionActive())throw std::logic_error("Explicit geometry export requires an inactive consumer trace");
#endif
            r.result.set_value(inner_->ExportGeometry(r.source,r.limit));
        }catch(...){r.result.set_exception(std::current_exception());}return;}

        if(c.op==Op::QueuedVisibilityBegin||c.op==Op::VisibilityBegin||c.op==Op::VisibilityEnd||c.op==Op::VisibilityRead||c.op==Op::VisibilityWait){
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(consumer_trace_&&consumer_trace_->SessionActive())consumer_trace_->Finish(2);
#endif
            if(c.op==Op::QueuedVisibilityBegin){inner_->BeginVisibilityReport();return;}
            auto&request=*b.visibility.at(c.a);VisibilityReply reply;
            if(c.op==Op::VisibilityBegin)inner_->BeginVisibilityReport();
            else if(c.op==Op::VisibilityEnd){
                TEMP_XBE_ZONE("Native visibility source binding");
                TEMP_XBE_ZONE_ID(request.report.value);
                if(request.owned)inner_->EndVisibilityReportInto(std::move(request.owned));
                else{
                    const bool later_marker = defer_visibility_at_marker_ &&
                        request.observation && !request.observation->delivery &&
                        published_work_marker_.load(std::memory_order_acquire) > b.id;
                    reply.report = later_marker ? inner_->EndVisibilityReportBeforeWorkMarker()
                                                : inner_->EndVisibilityReport();
                    if(!reply.report.value)throw std::logic_error("Invalid native visibility report");
                    if(request.observation){
                        request.observation->native_report=reply.report;
                        if(request.observation->delivery)inner_->QueueVisibilityResult(reply.report,request.observation->delivery);
                    }
                }
            }else if(c.op==Op::VisibilityRead){
                // Only this worker reads/consumes native query slots. A completed
                // observation stays immutable until the producer takes its value.
                if(request.observation&&request.observation->ready.load(std::memory_order_acquire))reply.value=request.observation->value;
                else{
                    const auto report=request.observation?request.observation->native_report:request.report;
                    if(!report.value)throw std::logic_error("Unbound native visibility report");
                    reply.value=inner_->ReadVisibilityReport(report);
                }
                if(request.observation){
                    if(reply.value&&!request.observation->ready.load(std::memory_order_relaxed))request.observation->Publish(*reply.value);
                    request.observation->scheduled.store(false,std::memory_order_release);
                }
            }else{
                if(!request.observation)inner_->WaitVisibilityReport(request.report);
                else if(!request.observation->ready.load(std::memory_order_acquire)){
                    const auto report=request.observation->native_report;
                    if(!report.value)throw std::logic_error("Unbound native visibility report");
                    inner_->WaitVisibilityReport(report);const auto value=inner_->ReadVisibilityReport(report);
                    if(!value)throw std::runtime_error("Waited native visibility report remained pending");
                    request.observation->Publish(*value);
                }
            }
            request.result.set_value(reply);return;
        }
        if(c.op==Op::GpuWorkInsert||c.op==Op::GpuWorkPending||c.op==Op::GpuWorkWait){
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(consumer_trace_&&consumer_trace_->SessionActive())consumer_trace_->Finish(2);
#endif
            auto&request=b.work_markers.at(c.a);
            if(c.op==Op::GpuWorkInsert){
                const auto marker=inner_->InsertGpuWorkMarker();
                if(request.binding){
                    if(marker.value<last_queued_work_native_)throw std::runtime_error("Native GPU work marker domain moved backwards");
                    last_queued_work_native_=marker.value;
                    if (request.binding->Publish(marker)) {
                        // Pair with registration under m_ so the producer
                        // cannot miss a notification between check and sleep.
                        std::lock_guard lock(m_);
                        done_cv_.notify_all();
                    }
                }
                if(request.report_result)gpu_work_result_.Publish(b.id, marker.value);
            }else{
                const auto marker=request.binding?request.binding->Native():request.marker;
                if(c.op==Op::GpuWorkPending)gpu_work_result_.Publish(b.id, inner_->GpuWorkPending(marker));
                else{inner_->WaitGpuWorkMarker(marker);gpu_work_result_.Publish(b.id, 0);}
            }
            return;
        }
        if(c.op==Op::DeviceFenceInsert||c.op==Op::DeviceFencePending||c.op==Op::DeviceFenceWait){
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            // These live query/wait results are not a replayable draw command.
            if(consumer_trace_&&consumer_trace_->SessionActive())consumer_trace_->Finish(2);
#endif
            auto&request=*b.device_fences.at(c.a);
            if(c.op==Op::DeviceFenceInsert)request.result.set_value(inner_->InsertDeviceFence().value);
            else if(c.op==Op::DeviceFencePending)request.result.set_value(inner_->DeviceFencePending(request.marker));
            else{inner_->WaitDeviceFence(request.marker);request.result.set_value(0);}
            return;
        }
        if(c.op==Op::MemoryRegion){
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            if(consumer_trace_&&consumer_trace_->SessionActive())consumer_trace_->Finish(2);
#endif
            inner_->UpdateMemoryRegion(c.a,{c.b,c.c,c.d});return;
        }
        if(c.op==Op::DeviceStatus||c.op==Op::DeviceProgress){
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            // A status reply is not yet a replayable render command. Close the
            // developer trace as incomplete, preserving actual rendering/query.
            if(consumer_trace_&&consumer_trace_->SessionActive())consumer_trace_->Finish(2);
#endif
            if(c.op==Op::DeviceProgress)b.progress.at(c.a)->result=inner_->ReadDeviceProgress();
            else b.statuses.at(c.a)->result=inner_->DeviceBusy();
            return;
        }
        const uint8_t* data = b.bytes.empty() ? nullptr : b.bytes.data() + c.data;
        #if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        const auto metadata=CommandMetadata(b,c);
        temp_recomp::ConsumerOperationScope observed_command(consumer_trace_.get(),uint32_t(c.op),c.capture_ticket,metadata);
        if(c.op==Op::Completion&&observed_command.sequence&&consumer_trace_&&consumer_trace_->SessionActive())input_clock_->PublishCompletion(consumer_trace_->SessionIdentity(),observed_command.sequence);
        {
        temp_recomp::ConsumerInputScope capture_scope(consumer_trace_.get(),c.capture_ticket,c.capture_kind,state_,c.op==Op::Geometry?observed_command.sequence:0);
        if(c.op==Op::Draw||c.op==Op::HostDraw||c.op==Op::Clear||c.op==Op::Geometry)temp_recomp::ObserveNativeStateInput(observed_command,state_);
        #endif
        switch (c.op) {
            case Op::State: ApplyState(b, data, c.size, c.VertexShaderIndex(), c.PixelShaderIndex(), c.a); break;
            case Op::Draw: inner_->Draw(state_, c.a, c.b, c.c, c.d ? data : nullptr); break;
            case Op::Geometry:
                if (c.b || c.d || c.VertexShaderIndex() >= 0 || c.PixelShaderIndex() >= 0)
                    ApplyState(b, data, c.b, c.VertexShaderIndex(), c.PixelShaderIndex(), c.d);
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
                temp_recomp::ObserveGeometryInput(observed_command,*b.geometries.at(c.a));
#endif
                inner_->DrawRecordedGeometry(state_,c.c,b.geometries.at(c.a));
                break;
            case Op::HostDraw: {
                VertexBuffer vertices{data, c.size, c.b};
                if (c.d) std::memcpy(&vertices, data, sizeof(vertices));
                inner_->DrawHostVertices(state_, c.a, c.c, vertices);
                break;
            }
            case Op::Clear: inner_->Clear(state_, c.a, c.size ? data : nullptr, c.b, c.c, c.f, c.d); break;
            case Op::Copy: inner_->Copy(ReadSurface(b,c.s1), ReadSurface(b,c.s2), c.a, c.b, c.c); break;
            case Op::HostCopy: {
                // The worker owns both captured ranges through the actual
                // CPU copy and upload recording. GPU commands own their
                // native resources independently once this call returns.
                auto owner = c.data ? std::move(b.surface_copy_owners.at(c.data - 1)) : temp_recomp::QueuedSurfaceCopyOwner{};
                inner_->CopyHost(ReadSurface(b, c.s1), ReadSurface(b, c.s2),
                    {{c.a ? reinterpret_cast<const CopyRect*>(b.bytes.data() + c.c) : nullptr, c.a},
                     {c.b ? reinterpret_cast<const CopyPoint*>(b.bytes.data() + c.d) : nullptr, c.b}, c.size});
                break;
            }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
            case Op::TargetTransfer:{auto&r=*b.transfers.at(c.a);
                if(r.snapshot)temp_recomp::ObserveTargetInput(observed_command,1,r.snapshot);
                try{auto surface=ReadSurface(b,c.s1);if(r.snapshot){inner_->ImportTarget(surface,r.snapshot,r.limit);r.result.set_value({});}
                    else{auto result=inner_->ExportTarget(surface,c.b!=0,r.limit);temp_recomp::ObserveTargetInput(observed_command,2,result);r.result.set_value(std::move(result));}
                    temp_recomp::ObserveTargetInput(observed_command,3);
                }catch(...){temp_recomp::ObserveTargetInput(observed_command,4);r.result.set_exception(std::current_exception());}break;}
#else
            case Op::TargetTransfer:{auto&r=*b.transfers.at(c.a);try{auto surface=ReadSurface(b,c.s1);if(r.snapshot){inner_->ImportTarget(surface,r.snapshot,r.limit);r.result.set_value({});}else r.result.set_value(inner_->ExportTarget(surface,c.b!=0,r.limit));}catch(...){r.result.set_exception(std::current_exception());}break;}
#endif
            case Op::RetainedTargets:
                ExecuteResidentTargetTransfer(b, *b.transfers.at(c.a)->resident);
                break;
            case Op::DiscardTargetBacking:
                inner_->DiscardRenderTargetBacking(c.a, c.b);
                break;
            case Op::PackedDepthReadback: {
                auto& result = *b.transfers.at(c.a)->packed_depth;
                try { result.set_value(inner_->ReadGuestLinearDepth(ReadSurface(b, c.s1))); }
                catch (...) { result.set_exception(std::current_exception()); }
                break;
            }
            case Op::Present: {
                using Phase = temp_recomp::DisplayPhase;
                temp_recomp::TitleDisplayPhase().NextFlip(
                    Phase::Clock::time_point(Phase::Clock::duration(int64_t(uint64_t(c.c) << 32 | c.b))));
                PresentOnWorker(ReadSurface(b,c.s1), b, c.a != 0);
                break;
            }
            case Op::Sync: inner_->Sync(c.a, c.b); break;
            case Op::SyncAliasedColor: inner_->SyncAliasedColor(c.a, c.b); break;
            case Op::RecordLate: inner_->RecordLate(c.a); break;
            case Op::Completion: {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
                auto marker=b.completions.at(c.a);std::shared_ptr<temp_recomp::CompletionInputObserver>completion_receipt;uint32_t completion_sink=0;
                if(observed_command.sequence&&consumer_trace_&&consumer_trace_->SessionActive()){completion_sink=consumer_trace_->CompletionSinkIdentity(marker.sink);try{completion_receipt=std::make_shared<temp_recomp::CompletionInputObserver>(marker.sink);marker.sink=completion_receipt;}catch(...){consumer_trace_->Finish(2);}}
#else
                const auto& marker=b.completions.at(c.a);
#endif
                try {
                    if(c.b&&(c.b==2||ReentrantCompletionPresentations())&&marker.sink->SupportsAcknowledgementService()){
                        std::lock_guard lock(completion_present_mutex_);completion_boundary_=marker;completion_boundary_source_=c.b==2;
                    }
                    if(c.b==2)inner_->QueueSourceCompletion(marker);else inner_->QueueCompletion(marker);
                    if(c.b)WaitCompletionBoundary(marker,c.b==2,b);
                }
                catch (...) {
                    ResetCompletionPresentation(std::current_exception());
                    marker.Complete(false);throw;
                }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
                if(completion_receipt&&consumer_trace_){const auto receipt=completion_receipt->Read();consumer_trace_->CompletionOutcome(observed_command.sequence,completion_sink,receipt.status,receipt.accepted,c.b,c.b?1u:0u);}
#endif
                break;
            }
            case Op::StopCompletionRetirement:inner_->StopCompletionRetirement();break;
            case Op::Flush: inner_->Flush(); break;
            case Op::Gamma: inner_->SetGamma(data); break;
        }
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
        }
        observed_command.End();
        if(consumer_trace_&&observed_command.sequence)input_clock_->Publish(consumer_trace_->SessionIdentity(),observed_command.sequence);
        if(consumer_trace_&&c.capture_start){consumer_trace_->StartSession();if(consumer_trace_->SessionActive()){input_clock_->Publish(consumer_trace_->SessionIdentity(),0);if(sync_callback_trace_)sync_callback_trace_->Start(consumer_trace_->SessionIdentity());}}
        if(consumer_trace_&&c.capture_end!=UINT32_MAX){if(sync_callback_trace_)sync_callback_trace_->Finish();input_clock_->Publish(0,0);consumer_trace_->Boundary(c.capture_end);}
#endif
    }

    // Producer-owned bounded index;worker commands share only atomic completion
    // observations. No image buffers, extra worker or guessed GPU result.
    std::unordered_map<uint64_t,std::shared_ptr<VisibilityObservation>> visibility_observations_;
    temp_recomp::GpuWorkMarkerPolicy gpu_work_marker_policy_;
    temp_recomp::OrderedQueueResult gpu_work_result_;
    const bool defer_visibility_at_marker_ = temp_recomp::VisibilityDefersAtWorkMarker(
        std::getenv("TEMP_RECOMP_DEFER_VISIBILITY_SUBMIT"));
    std::atomic<uint64_t> published_work_marker_{0};
    std::unique_ptr<temp_recomp::QueuedGpuWorkMarkers> queued_work_markers_;
    uint64_t last_queued_work_native_=0; // Worker-only native binding order.
    uint64_t visibility_report_serial_=uint64_t(1)<<32; // Never truncate,reuse or wrap an outer identity.
    bool visibility_query_active_=false;
    size_t geometry_pending_bytes_=0;
    uint64_t geometry_pending_batch_=0;
    std::unique_ptr<Backend> inner_;
    const std::array<uint64_t, 2> heap_observation_frames_ = temp_recomp::HostHeapObservationFrames();
    uint64_t observed_worker_presents_ = 0;
    const bool merge_state_runs_ = [] {
        const char* value = std::getenv("TEMP_RECOMP_COALESCE_QUEUED_STATE");
        return value && std::strcmp(value, "1") == 0;
    }();
    std::atomic<uint64_t> queued_state_bytes_{0}, merged_state_headers_{0};
    const temp_recomp::RenderQueueGuestMemory guest_memory_;
    temp_recomp::ProducerPageSource* producer_page_source_ = dynamic_cast<temp_recomp::ProducerPageSource*>(inner_.get());
    std::unique_ptr<SurfaceSource> surface_source_;
    std::unique_ptr<ImageSource> image_source_;
    std::unique_ptr<VertexStreamSource> stream_source_;
    bool native_images_sent_=false;
    std::unique_ptr<PaletteSource> palette_source_;
    bool native_palettes_sent_ = false;
    const bool capture_state_;
    // XBE_STATE_VERIFY: every state piece compared, and a change no mark covered logged; XBE_NO_STATE_DIRTY: every
    // piece compared, as before the marks
    const bool verify_ = std::getenv("XBE_STATE_VERIFY") != nullptr;
    const bool all_ = verify_ || std::getenv("XBE_NO_STATE_DIRTY") != nullptr;
    std::vector<StatePiece> pieces_;
    std::array<std::pair<uint16_t, uint16_t>, State::kDirtyWords * 64> block_pieces_{};  // a block's pieces, [from, end)
    std::array<uint64_t, State::kDirtyWords> published_blocks_{}, native_blocks_{};
    std::vector<uint8_t> reported_;  // XBE_STATE_VERIFY: pieces named
    uint32_t unmarked_ = 0;
    bool source_tables_sent_ = true;

    // the title's thread
    struct HeaderCopy {
        uint32_t at = 0;
        uint64_t made = 0;  // ring_pos_ after it was written
        uint8_t bytes[kHeaderBytes];
    };
    std::unordered_map<uint32_t, HeaderCopy> headers_;
    // the last few lookups, in front of the maps (their elements stay put)
    template <typename T>
    struct Recent {
        uint32_t key = 0;
        T* value = nullptr;
    };
    std::array<Recent<HeaderCopy>, 64> recent_headers_{};
    std::array<Recent<uint64_t>, 64> recent_uses_{};
    uint32_t ring_ = 0;
    uint64_t ring_pos_ = 0;
    Batch* cur_ = nullptr;
    temp_recomp::ShaderPreparationWindow vertex_hints_;
    QueuedDrawShaderPreparation* queued_draw_preparation_ = nullptr;
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    std::unique_ptr<temp_recomp::ProducerInputTrace>producer_trace_=temp_recomp::ProducerInputTrace::FromEnvironment();
    std::shared_ptr<temp_recomp::ConsumerInputClock>input_clock_=std::make_shared<temp_recomp::ConsumerInputClock>();
    std::unique_ptr<temp_recomp::ConsumerInputTrace>consumer_trace_=producer_trace_?std::make_unique<temp_recomp::ConsumerInputTrace>(producer_trace_->Directory()):nullptr;
    std::shared_ptr<temp_recomp::SyncCallbackInputTrace>sync_callback_trace_=producer_trace_?std::make_shared<temp_recomp::SyncCallbackInputTrace>(producer_trace_->Directory(),input_clock_):nullptr;
    bool producer_close_pending_=false;
    std::array<uint64_t,State::kDirtyWords>producer_marks_{};
#endif
    State sent_;
    uint64_t state_publication_epoch_=0;
    const State*state_origin_=nullptr;
    bool state_needs_resync_ = false;
    bool owned_state_last_=false;  // the state as the render thread will have it
    std::unordered_map<uint32_t, uint64_t> last_use_;
    temp_recomp::RenderTargetWrites written_;
    std::unordered_set<uint64_t> logged_;   // perf diagnostic: read-backs named once, by address and kind
    uint64_t next_id_ = 0, last_present_ = 0;
    uint64_t last_device_status_=0;bool last_device_idle_=false;

    // the render thread
    State state_;

    std::mutex completion_present_mutex_;
    std::condition_variable completion_present_changed_;
    temp_recomp::CompletionMarker completion_boundary_;
    bool completion_boundary_source_=false;
    CompletionPresentation* completion_presentation_ = nullptr; // Borrowed while the callback waits.
    bool completion_presentation_running_=false;
#if defined(TEMP_RECOMP_QUEUE_RETIREMENT_DIAGNOSTICS) && TEMP_RECOMP_QUEUE_RETIREMENT_DIAGNOSTICS
    // Optional aggregate wall time only;read after join,never an early ack.
    const bool measure_retirement_=[] {const char*v=std::getenv("TEMP_RECOMP_QUEUE_RETIREMENT_TIMING");
        if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_QUEUE_RETIREMENT_TIMING must be0or1");}();
    uint64_t retired_storage_ns_=0,retired_storage_batches_=0;
#endif
    std::thread worker_;
    std::mutex m_;
    size_t geometry_retired_private_ = 0; // Protected by m_, published with done_.
    size_t active_geometry_private_bytes_ = 0; // Protected by m_, belongs to the next completion.
    std::condition_variable cv_, done_cv_;
    uint64_t earliest_batch_wait_ = UINT64_MAX; // Protected by m_.
    BatchChain queue_;
    BatchChain free_;
    std::atomic<uint64_t> done_{0};
    bool stop_ = false, exited_ = false;
    std::exception_ptr failure_; // protected by m_;propagated on submit/wait
};

}  // namespace

std::unique_ptr<Backend> CreateNativeRenderQueue(std::unique_ptr<Backend> inner,
    std::unique_ptr<PaletteSource> palettes, std::unique_ptr<ImageSource> images,
    std::unique_ptr<SurfaceSource> surfaces, std::unique_ptr<VertexStreamSource> streams,
    temp_recomp::RenderQueueGuestMemory guest_memory) {
    if (bool(guest_memory.allocate_scratch) != bool(guest_memory.release_scratch))
        throw std::invalid_argument("Render queue guest scratch needs both allocator and release");
    return std::make_unique<Threaded>(std::move(inner), std::move(palettes), std::move(images),
                                      std::move(surfaces), std::move(streams), guest_memory);
}

void SelectSourcePresentationGpuWork(Backend& backend) {
    if (auto* queue = dynamic_cast<Threaded*>(&backend)) queue->SelectSourcePresentationGpuWork();
}

}  // namespace gpu
