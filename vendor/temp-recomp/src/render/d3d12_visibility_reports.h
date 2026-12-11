#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <algorithm>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <mutex>
#include <utility>
#include "native_visibility_delivery.h"
namespace temp_recomp {
// Lazy, bounded query storage. Occlusion scopes are split at actual command
// list submissions, so Begin/End never cross a D3D12 command-list boundary.
class D3D12VisibilityReports {
    static constexpr unsigned kReports=gpu::kVisibilityReportCapacity,kSegments=2*kReports;
    static_assert(std::has_single_bit(kReports));
    static constexpr uint64_t kReadbackBytes = 2 * kSegments * sizeof(uint64_t);
    template<unsigned Capacity>
    class OccupiedSlots {
        static_assert(Capacity % 64 == 0);
        std::array<uint64_t, Capacity / 64> words_{};
    public:
        void Add(unsigned index) noexcept { words_[index / 64] |= uint64_t{1} << (index % 64); }
        void Remove(unsigned index) noexcept { words_[index / 64] &= ~(uint64_t{1} << (index % 64)); }
        unsigned FirstFree() const noexcept {
            for (unsigned word = 0; word < words_.size(); ++word) {
                const uint64_t available = ~words_[word];
                if (available) return word * 64 + std::countr_zero(available);
            }
            return Capacity;
        }
        template<class Predicate>
        unsigned Find(Predicate&& predicate) const {
            for (unsigned word = 0; word < words_.size(); ++word) {
                // The visit may retire the current slot. Traverse a copy of its bits.
                for (uint64_t remaining = words_[word]; remaining; remaining &= remaining - 1) {
                    const unsigned index = word * 64 + std::countr_zero(remaining);
                    if (predicate(index)) return index;
                }
            }
            return Capacity;
        }
        template<class Visit>
        void ForEach(Visit&& visit) const {
            Find([&](unsigned index) { visit(index); return false; });
        }
    };
    mutable std::mutex mutex_;
    std::atomic<bool> initialized_{false};
    struct Report {
        uint64_t id = 0, timestamp = 0, last_fence = 0;
        double samples = 0;  // console pixels
        // An open segment is pending submission even before its resolve is recorded.
        uint16_t pending = 0, unsubmitted = 0;
        bool ended = false, discard = false, delivery = false;
    };
    static_assert(kSegments <= UINT16_MAX);
    // The report cannot be released while any of its segments are pending.
    struct Segment {uint64_t fence=0;unsigned report_slot=kReports;bool closed=false,final=false;double guest_per_sample=1;};
    std::array<Report,kReports> reports_{};
    std::array<Segment,kSegments> segments_{};
    OccupiedSlots<kReports> live_reports_;
    OccupiedSlots<kSegments> live_segments_;
    // Closed segments attach to the next successful command-list submission.
    OccupiedSlots<kSegments> awaiting_submission_;
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> counts_,times_;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback_;
    const uint64_t* mapped_=nullptr;
    uint64_t serial_=0,frequency_=0;
    double guest_per_sample_=1;
    uint64_t collected_fence_ = 0;
    bool collection_changed_ = false;
    // Begin selects a slot under the mutex. Guest-visible handles still use
    // the full serial, so recycling a slot cannot revive a stale handle.
    unsigned active_slot_=kReports,open_=kSegments;
    struct CaptureObservation {uint64_t id=0;std::shared_ptr<gpu::VisibilityResultState>value;};
    // Allocated for diagnostics only. Normal queries allocate no observers.
    std::unique_ptr<std::array<CaptureObservation,kReports>>capture_;
    unsigned ReportSlot(uint64_t id) const {
        const unsigned index = unsigned(id % kReports);
        if (!id || reports_[index].id != id)
            throw std::invalid_argument("Stale/unknown native visibility report");
        return index;
    }
    Report& Find(uint64_t id) { return reports_[ReportSlot(id)]; }
    // Console pixels. What was seen at all stays seen.
    static uint32_t Count(const Report& report) {
        return report.samples > 0 ? uint32_t((std::max)(uint64_t(1), uint64_t(report.samples + .5))) : 0;
    }
    void ReleaseReport(unsigned index) {
        reports_[index] = {};
        live_reports_.Remove(index);
    }
    void CloseSegment(ID3D12GraphicsCommandList*cl,bool final){
        if(open_==kSegments)throw std::logic_error("Visibility segment was not opened");
        const unsigned index=open_;auto&s=segments_[index];
        cl->EndQuery(counts_.Get(),D3D12_QUERY_TYPE_OCCLUSION,index);
        if(final)cl->EndQuery(times_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,index);
        s.closed=true;s.final=final;open_=kSegments;
        awaiting_submission_.Add(index);
    }

    void ResolvePending(ID3D12GraphicsCommandList* cl, ID3D12QueryHeap* heap,
                        D3D12_QUERY_TYPE type, bool timestamps) {
        unsigned first = 0, end = 0;
        const uint64_t plane = timestamps ? kSegments : 0;
        const auto emit = [&] {
            if (first != end)
                cl->ResolveQueryData(heap, type, first, end - first, readback_.Get(),
                                     (plane + first) * sizeof(uint64_t));
        };
        awaiting_submission_.ForEach([&](unsigned index) {
            if (timestamps && !segments_[index].final) return;
            if (index != end) {
                emit();
                first = index;
            }
            end = index + 1;
        });
        emit();
    }
public:
    ~D3D12VisibilityReports(){if(mapped_)readback_->Unmap(0,nullptr);}
    bool Active()const{std::lock_guard lock(mutex_);return active_slot_!=kReports;}
    // Host pixels a console pixel covers at this render scale: titles compare the counts with the console's.
    // Holds for segments opened from now on.
    void SetRenderScale(float scale){std::lock_guard lock(mutex_);guest_per_sample_=1/(double(scale)*scale);}
    uint64_t ActiveIdentity()const{
        std::lock_guard lock(mutex_);
        return active_slot_==kReports ? 0 : reports_[active_slot_].id;
    }
    // Call after a real full Flush. The newly reopened active segment has no
    // draws yet;the accumulated prefix is copied without ending/resetting it.
    std::pair<gpu::VisibilityReport,uint32_t>CaptureBoundary(uint64_t completed){
        std::lock_guard lock(mutex_);CollectLocked(completed);if(active_slot_==kReports)return {};
        const auto slot = active_slot_;
        const auto incomplete = live_segments_.Find([&](unsigned index) {
            const auto& segment = segments_[index];
            return segment.report_slot == slot && segment.closed && (!segment.fence || segment.fence > completed);
        });
        if (incomplete != kSegments) throw std::logic_error("Capture boundary has incomplete query segments");
        return {{reports_[slot].id},Count(reports_[slot])};
    }
    // Verification draws must never enter a live game's unfinished counter.
    // Keep its report and accumulated samples;only its current GPU segment ends.
    gpu::VisibilityReport SuspendCapture(ID3D12GraphicsCommandList*cl){
        std::lock_guard lock(mutex_);if(active_slot_==kReports)return {};
        if(open_!=kSegments)CloseSegment(cl,false);
        gpu::VisibilityReport saved{reports_[active_slot_].id};active_slot_=kReports;return saved;
    }
    template<class Wait>void ResumeCapture(gpu::VisibilityReport saved,ID3D12GraphicsCommandList*cl,uint64_t completed,Wait&&wait){
        std::unique_lock lock(mutex_);if(!saved.value||active_slot_!=kReports||open_!=kSegments)throw std::logic_error("Invalid suspended capture counter");
        const auto slot=ReportSlot(saved.value);
        const auto& r=reports_[slot];if(r.ended||r.discard||r.delivery)throw std::logic_error("Suspended capture counter ownership changed");
        active_slot_=slot;
        CollectLocked(completed);
        OpenSegmentLocked(cl,wait,lock);
    }
    void BeginCapture(){std::lock_guard lock(mutex_);if(capture_)throw std::logic_error("Visibility capture is already active");capture_=std::make_unique<std::array<CaptureObservation,kReports>>();}
    void EndCapture(){std::lock_guard lock(mutex_);capture_.reset();}
    void ObserveCapture(gpu::VisibilityReport report,std::shared_ptr<gpu::VisibilityResultState>value){
        std::lock_guard lock(mutex_);auto&r=Find(report.value);
        if(!capture_||!r.ended||!value||!value->Pending())throw std::invalid_argument("Invalid visibility capture observation");
        for(const auto&entry:*capture_)if(entry.id==report.value)throw std::invalid_argument("Duplicate visibility capture observer");
        for (auto& entry : *capture_) if (!entry.id) {
            entry = {report.value, std::move(value)};
            // This report may already be complete without a new GPU signal.
            collection_changed_ = true;
            return;
        }
        throw std::length_error("Visibility capture observation capacity exhausted");
    }
    bool Initialized() const noexcept {
        return initialized_.load(std::memory_order_acquire);
    }
    bool HasOpenSegment() const {
        if (!Initialized()) return false;
        std::lock_guard lock(mutex_);
        return open_ != kSegments;
    }
    void Initialize(ID3D12Device*dev,ID3D12CommandQueue*queue){
        std::lock_guard lock(mutex_);if(counts_)return;
        D3D12_QUERY_HEAP_DESC q{};q.Count=kSegments;q.Type=D3D12_QUERY_HEAP_TYPE_OCCLUSION;
        Microsoft::WRL::ComPtr<ID3D12QueryHeap>counts,times;
        if(FAILED(dev->CreateQueryHeap(&q,IID_PPV_ARGS(&counts))))throw std::runtime_error("Native visibility count heap failed");
        q.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        if(FAILED(dev->CreateQueryHeap(&q,IID_PPV_ARGS(&times))))throw std::runtime_error("Native visibility time heap failed");
        D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd{};rd.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;rd.Width=kReadbackBytes;
        rd.Height=1;rd.DepthOrArraySize=rd.MipLevels=1;rd.SampleDesc.Count=1;rd.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Microsoft::WRL::ComPtr<ID3D12Resource>rb;
        if(FAILED(dev->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&rd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&rb))))throw std::runtime_error("Native visibility readback failed");
        if(FAILED(queue->GetTimestampFrequency(&frequency_))||!frequency_||frequency_>UINT64_MAX/1000000000ull)throw std::runtime_error("Native visibility timestamp frequency failed");
        void*p=nullptr;D3D12_RANGE range{0,kReadbackBytes};
        if(FAILED(rb->Map(0,&range,&p)))throw std::runtime_error("Native visibility map failed");
        mapped_=static_cast<const uint64_t*>(p);counts_=std::move(counts);times_=std::move(times);readback_=std::move(rb);
        // Query storage is published once for this backend's lifetime.
        initialized_.store(true, std::memory_order_release);
    }
    void CollectLocked(uint64_t completed){
        if(completed==UINT64_MAX)throw std::runtime_error("GPU removed during native visibility report");
        if (!collection_changed_ && completed == collected_fence_) return;
        live_segments_.ForEach([&](unsigned i) {
            auto&s=segments_[i];if(!s.closed||!s.fence||s.fence>completed)return;
            auto&r=reports_[s.report_slot];uint64_t samples=0,ticks=0;
            std::memcpy(&samples,mapped_+i,8);r.samples+=double(samples)*s.guest_per_sample;
            if(s.final){std::memcpy(&ticks,mapped_+kSegments+i,8);r.timestamp=(ticks/frequency_)*1000000000ull+(ticks%frequency_)*1000000000ull/frequency_;}
            if(!r.pending)throw std::logic_error("Visibility segment accounting underflow");
            --r.pending;s={};live_segments_.Remove(i);
        });
        live_reports_.ForEach([&](unsigned index) {
            auto& r = reports_[index];
            if (r.pending) return;
            if(r.ended&&capture_)for(auto&entry:*capture_)if(entry.id==r.id){
                // Copy only after the real segment fences completed. Never
                // consume the report or change its game-owned delivery flag.
                entry.value->Publish({r.timestamp,Count(r)});entry={};break;
            }
            if(r.discard)ReleaseReport(index);
        });
        collected_fence_ = completed;
        collection_changed_ = false;
    }
    // The caller holds the lock and has collected its completed fence value.
    template<class Wait>void OpenSegmentLocked(ID3D12GraphicsCommandList*cl,Wait&&wait,std::unique_lock<std::mutex>&lock){
        unsigned index=live_segments_.FirstFree();
        if(index==kSegments){
            uint64_t first=UINT64_MAX;for(auto&s:segments_)if(s.fence)first=std::min(first,s.fence);
            if(first==UINT64_MAX)throw std::length_error("Unsubmitted native visibility segments exhausted");
            lock.unlock();try{wait(first);}catch(...){lock.lock();throw;}lock.lock();CollectLocked(first);index=live_segments_.FirstFree();
            if(index==kSegments)throw std::length_error("Native visibility segment retirement failed");
        }
        const auto slot=active_slot_;segments_[index].report_slot=slot;segments_[index].guest_per_sample=guest_per_sample_;open_=index;
        ++reports_[slot].pending;
        ++reports_[slot].unsubmitted;
        live_segments_.Add(index);
        cl->BeginQuery(counts_.Get(),D3D12_QUERY_TYPE_OCCLUSION,index);
    }
    void Collect(uint64_t completed){std::lock_guard lock(mutex_);CollectLocked(completed);}
    template<class Completed, class Wait>
    void OpenSegmentWithCompletion(ID3D12GraphicsCommandList* cl, Completed&& completed, Wait&& wait) {
        if (!Initialized()) return;
        std::unique_lock lock(mutex_);
        if (active_slot_ == kReports || open_ != kSegments) return;
        CollectLocked(completed());
        OpenSegmentLocked(cl,wait,lock);
    }
    template<class Wait>
    void OpenSegment(ID3D12GraphicsCommandList* cl, uint64_t completed, Wait&& wait) {
        OpenSegmentWithCompletion(cl,[completed]{return completed;},std::forward<Wait>(wait));
    }
    template<class Wait>void Begin(ID3D12GraphicsCommandList*cl,uint64_t completed,Wait&&wait){
        std::unique_lock lock(mutex_);CollectLocked(completed);
        // A repeated CLEAR starts a new counter;old GPU writes retain ownership
        // until completion even though their result is no longer requested.
        if(active_slot_!=kReports){
            CloseSegment(cl,false);
            auto& r=reports_[active_slot_];r.ended=r.discard=true;active_slot_=kReports;
        }
        const auto slot = live_reports_.FirstFree();
        if(slot==kReports)throw std::length_error("Unconsumed native visibility reports exhausted");
        // The opaque handle includes the slot for direct lookup. Its
        // serial still distinguishes successive owners of the slot.
        if (serial_ == UINT64_MAX / kReports)
            throw std::overflow_error("Native visibility identity wrapped");
        reports_[slot].id = ++serial_ * kReports + slot;
        live_reports_.Add(slot);
        active_slot_ = slot;
        OpenSegmentLocked(cl,wait,lock);
    }
    gpu::VisibilityReport End(ID3D12GraphicsCommandList*cl){
        std::lock_guard lock(mutex_);
        if(active_slot_==kReports)throw std::logic_error("Visibility report without active counter");
        auto&r=reports_[active_slot_];CloseSegment(cl,true);r.ended=true;
        gpu::VisibilityReport result{r.id};active_slot_=kReports;return result;
    }
    void BeforeSubmit(ID3D12GraphicsCommandList*cl){
        if (!Initialized()) return;
        std::lock_guard lock(mutex_);
        if(active_slot_!=kReports&&open_!=kSegments)CloseSegment(cl,false);
        // Resolve only ended queries from this list. Keeping counts and
        // timestamps in separate planes lets adjacent slots share a command.
        ResolvePending(cl, counts_.Get(), D3D12_QUERY_TYPE_OCCLUSION, false);
        ResolvePending(cl, times_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, true);
    }
    void Submitted(uint64_t fence){
        if (!Initialized() || !fence) return;
        std::lock_guard lock(mutex_);
        // Completion can be observed before this fence is attached to its queries.
        if (fence <= collected_fence_) collection_changed_ = true;
        awaiting_submission_.ForEach([&](unsigned index) {
            auto& segment = segments_[index];
            auto& report = reports_[segment.report_slot];
            segment.fence = fence;
            report.last_fence = std::max(report.last_fence, fence);
            --report.unsubmitted;
            awaiting_submission_.Remove(index);
        });
    }
    bool NeedsSubmission(gpu::VisibilityReport id){
        std::lock_guard lock(mutex_);
        return Find(id.value).unsubmitted != 0;
    }
    uint64_t LastFence(gpu::VisibilityReport id){
        std::lock_guard lock(mutex_);const auto& report=Find(id.value);
        if (report.unsubmitted) throw std::logic_error("Visibility wait on unsubmitted segment");
        return report.last_fence;
    }
    uint64_t TransferDelivery(gpu::VisibilityReport id){
        std::lock_guard lock(mutex_);auto&r=Find(id.value);
        if(!r.ended||r.delivery||!r.last_fence)throw std::invalid_argument("Visibility report cannot transfer delivery");
        if(r.unsubmitted)throw std::logic_error("Visibility delivery has unsubmitted segments");
        r.delivery=true;return r.last_fence;
    }
    std::optional<gpu::VisibilityResult> Read(gpu::VisibilityReport id,uint64_t completed,bool delivery=false){
        std::lock_guard lock(mutex_);CollectLocked(completed);const auto index=ReportSlot(id.value);auto&r=reports_[index];
        if(r.delivery!=delivery)throw std::invalid_argument("Visibility report delivery owner mismatch");
        if(!r.ended||r.pending)return std::nullopt;
        gpu::VisibilityResult result{r.timestamp,Count(r)};ReleaseReport(index);return result;
    }
};
}
