// Bounded optional diagnostics for one direct queue. No game addresses or Tracy dependency.
#pragma once
#include <windows.h>
#include <d3d12.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>

namespace temp_recomp {
inline bool TimestampFenceReady(uint64_t completed, uint64_t target) {
    return target && target != UINT64_MAX && completed != UINT64_MAX && completed >= target;
}

// Calibrated offsets are diagnostic estimates, not completion or GPU utilization.
struct GpuClockCalibration { uint64_t gpu, cpu, gpu_hz, cpu_hz; };
struct GpuQueueTiming { double submit_to_gpu_ms, execution_ms, gpu_to_observation_ms; };
inline std::optional<GpuQueueTiming> CorrelateGpuQueueTiming(uint64_t submitted, uint64_t observed,
        uint64_t begin, uint64_t end, GpuClockCalibration clock) {
    if (!submitted || observed < submitted || end < begin || !clock.gpu_hz || !clock.cpu_hz ||
        begin == UINT64_MAX || end == UINT64_MAX || clock.gpu == UINT64_MAX || clock.cpu == UINT64_MAX)
        return {};
    const auto delta=[](uint64_t a,uint64_t b) {return a>=b?double(a-b):-double(b-a);};
    const double start=delta(begin,clock.gpu)*1000.0/double(clock.gpu_hz);
    const double finish=delta(end,clock.gpu)*1000.0/double(clock.gpu_hz);
    const double submit=delta(submitted,clock.cpu)*1000.0/double(clock.cpu_hz);
    const double observe=delta(observed,clock.cpu)*1000.0/double(clock.cpu_hz);
    return GpuQueueTiming{start-submit,double(end-begin)*1000.0/double(clock.gpu_hz),observe-finish};
}

class D3D12BatchTimers {
public:
    static constexpr unsigned kCapacity = 64;
    static constexpr uint64_t kReadbackBytes = kCapacity * 2 * sizeof(uint64_t);
    struct Sample { uint64_t tag, begin, end; double milliseconds; uint64_t fence=0,submitted_qpc=0; };
    D3D12BatchTimers() = default;
    D3D12BatchTimers(const D3D12BatchTimers&) = delete;
    D3D12BatchTimers& operator=(const D3D12BatchTimers&) = delete;

    ~D3D12BatchTimers() {
        // Only teardown may wait. The normal collection path never waits or signals.
        // A failed submission without an associated fence cannot be safely retired.
        bool safe = active_ != Phase::Resolved;
        if (safe && latest_ && !TimestampFenceReady(fence_->GetCompletedValue(), latest_)) {
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (event) {
                const HRESULT hr = fence_->SetEventOnCompletion(latest_, event);
                if (SUCCEEDED(hr)) WaitForSingleObject(event, 5000);
                CloseHandle(event);
            }
            safe = TimestampFenceReady(fence_->GetCompletedValue(), latest_);
        }
        if (!safe) {
            // Abnormal shutdown only: retain this bounded allocation rather than
            // release objects a submitted command list may still reference.
            (void)queries_.Detach(); (void)readback_.Detach();
        }
    }

    HRESULT Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Fence* fence) {
        if (!device || !queue || !fence || queries_ || queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
            return E_INVALIDARG;
        uint64_t frequency = 0;
        HRESULT hr = queue->GetTimestampFrequency(&frequency);
        if (FAILED(hr) || !frequency) return FAILED(hr) ? hr : E_FAIL;
        Microsoft::WRL::ComPtr<ID3D12QueryHeap> queries;
        D3D12_QUERY_HEAP_DESC qd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2 * kCapacity, 0};
        hr = device->CreateQueryHeap(&qd, IID_PPV_ARGS(&queries));
        if (FAILED(hr)) return hr;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; rd.Width = kReadbackBytes; rd.Height = 1;
        rd.DepthOrArraySize = rd.MipLevels = 1; rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_READBACK;
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
        if (FAILED(hr)) return hr;
        allocation_bytes_ = device->GetResourceAllocationInfo(0, 1, &rd).SizeInBytes;
        queries_ = std::move(queries); readback_ = std::move(readback);
        fence_ = fence; frequency_ = frequency;
        return S_OK;
    }

    bool Begin(ID3D12GraphicsCommandList* list, uint64_t tag) {
        if (!queries_ || !list || active_ != Phase::None || failed_) return false;
        if (pending_ == kCapacity) { ++dropped_; return false; }
        const unsigned slot = (head_ + pending_) % kCapacity;
        slots_[slot].tag = tag;
        active_ = Phase::Recording;
        list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2);
        return true;
    }
    bool End(ID3D12GraphicsCommandList* list) {
        if (!list || active_ != Phase::Recording) return false;
        const unsigned slot = (head_ + pending_) % kCapacity;
        list->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2 + 1);
        list->ResolveQueryData(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot * 2, 2,
                              readback_.Get(), slot * 2 * sizeof(uint64_t));
        active_ = Phase::Resolved;
        return true;
    }
    // Caller discarded the unsubmitted command list containing this begin marker.
    // Never abandon resolved timestamps awaiting association with a real fence.
    bool DiscardUnsubmittedRecording() {
        if (active_ != Phase::Recording) return false;
        active_ = Phase::None;
        return true;
    }
    // Call only after ExecuteCommandLists and a successful queue Signal on this fence.
    bool Submitted(uint64_t value, uint64_t submitted_qpc = 0) {
        if (active_ != Phase::Resolved || !value || value == UINT64_MAX || value <= latest_) return false;
        slots_[(head_ + pending_) % kCapacity].fence = value;
        slots_[(head_ + pending_) % kCapacity].submitted_qpc = submitted_qpc;
        latest_ = value; ++pending_; active_ = Phase::None;
        return true;
    }
    template<class Emit> HRESULT Collect(Emit emit) {
        if (!pending_) return S_OK;
        const uint64_t done = fence_->GetCompletedValue();
        if (done == UINT64_MAX) { failed_ = true; return DXGI_ERROR_DEVICE_REMOVED; }
        if (!TimestampFenceReady(done, slots_[head_].fence)) return S_FALSE;
        // Map only completed entries. No waiting and no CPU image readback.
        D3D12_RANGE range{0, static_cast<SIZE_T>(kReadbackBytes)};
        void* bytes = nullptr;
        const HRESULT hr = readback_->Map(0, &range, &bytes);
        if (FAILED(hr)) { failed_ = true; return hr; }
        std::array<Sample, kCapacity> results{};
        unsigned count = 0;
        while (pending_ && TimestampFenceReady(done, slots_[head_].fence)) {
            uint64_t pair[2];
            std::memcpy(pair, static_cast<const uint8_t*>(bytes) + head_ * 2 * sizeof(uint64_t), sizeof(pair));
            if (pair[1] >= pair[0]) {
                results[count++] = {slots_[head_].tag, pair[0], pair[1],
                                    double(pair[1] - pair[0]) * 1000.0 / double(frequency_),
                                    slots_[head_].fence,slots_[head_].submitted_qpc};
            } else { ++invalid_; }
            --pending_; head_ = (head_ + 1) % kCapacity;
        }
        D3D12_RANGE empty{0, 0}; readback_->Unmap(0, &empty);
        for (unsigned i = 0; i < count; ++i) emit(results[i]);
        return S_OK;
    }
    unsigned Pending() const { return pending_; }
    // Includes invalid timestamp pairs so a report cannot silently undercount a frame.
    uint64_t Dropped() const { return dropped_ + invalid_; }
    uint64_t Invalid() const { return invalid_; }
    uint64_t ReadbackAllocationBytes() const { return allocation_bytes_; }
    uint64_t Frequency() const { return frequency_; }

private:
    enum class Phase { None, Recording, Resolved };
    struct Slot { uint64_t fence = 0, tag = 0, submitted_qpc = 0; };
    std::array<Slot, kCapacity> slots_{};
    Microsoft::WRL::ComPtr<ID3D12QueryHeap> queries_;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback_;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    uint64_t frequency_ = 0, latest_ = 0, dropped_ = 0, invalid_ = 0, allocation_bytes_ = 0;
    unsigned head_ = 0, pending_ = 0;
    Phase active_ = Phase::None;
    bool failed_ = false;
};
}
