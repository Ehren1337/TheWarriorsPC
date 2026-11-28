#pragma once

#include "deferred_access_observer.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <utility>

namespace temp_recomp {

// Tracks kernel-mediated writes to the pages a source capture may protect.
// Configure before admitting writes and keep the gate alive through every
// completion and capture. Guest stores and mapping changes have their own
// protection protocols.
class HostWriteExclusion final {
public:
    struct Range {
        const void* data;
        size_t bytes;
    };

    explicit HostWriteExclusion(std::array<Range, 2> ranges, const DeferredAccessObserver* observer = nullptr)
        : ranges_(ranges), observer_(observer) {
        for (const auto& range : ranges_) {
            if (!range.data || !range.bytes ||
                range.bytes - 1 > UINTPTR_MAX - reinterpret_cast<uintptr_t>(range.data))
                throw std::invalid_argument("Invalid host-write exclusion range");
        }
        if (Overlaps(ranges_[0], ranges_[1]))
            throw std::invalid_argument("Overlapping host-write exclusion ranges");
    }
    ~HostWriteExclusion() {
        if (state_.load(std::memory_order_relaxed)) std::terminate();
    }

    HostWriteExclusion(const HostWriteExclusion&) = delete;
    HostWriteExclusion& operator=(const HostWriteExclusion&) = delete;
    bool Observes(const DeferredAccessObserver& observer) const noexcept { return observer_ == &observer; }

    // The host owns initialization and binds before admitting any access.
    bool BindObserverBeforeUse(const DeferredAccessObserver& observer) noexcept {
        if (state_.load(std::memory_order_relaxed) || (observer_ && observer_ != &observer)) return false;
        observer_ = &observer;
        return true;
    }

    // Bind before starting native writers and unbind after quiescing them.
    // These synchronous stores share the same gate as admitted host I/O.
    class Binding {
    public:
        explicit Binding(HostWriteExclusion& gate) : gate_(&gate) {
            HostWriteExclusion* empty = nullptr;
            if (!native_gate_.compare_exchange_strong(empty, gate_, std::memory_order_acq_rel))
                throw std::logic_error("A native guest write exclusion is already bound");
        }
        Binding(const Binding&) = delete;
        Binding& operator=(const Binding&) = delete;
        ~Binding() {
            if (!native_gate_.compare_exchange_strong(gate_, nullptr, std::memory_order_acq_rel))
                std::terminate();
        }
    private:
        HostWriteExclusion* gate_;
    };

    class WriteLease {
        friend class HostWriteExclusion;
        HostWriteExclusion* owner_ = nullptr;
        explicit WriteLease(HostWriteExclusion* owner) noexcept : owner_(owner) {}
    public:
        WriteLease() = default;
        WriteLease(const WriteLease&) = delete;
        WriteLease(WriteLease&& other) noexcept : owner_(std::exchange(other.owner_, nullptr)) {}
        ~WriteLease() {
            if (owner_) owner_->state_.fetch_sub(1, std::memory_order_acq_rel);
        }
        explicit operator bool() const noexcept { return owner_ != nullptr; }
    };

    class CaptureLease {
        friend class HostWriteExclusion;
        HostWriteExclusion* owner_ = nullptr;
        explicit CaptureLease(HostWriteExclusion* owner) noexcept : owner_(owner) {}
    public:
        CaptureLease() = default;
        CaptureLease(const CaptureLease&) = delete;
        CaptureLease(CaptureLease&& other) noexcept : owner_(std::exchange(other.owner_, nullptr)) {}
        ~CaptureLease() {
            if (!owner_) return;
            owner_->state_.store(0, std::memory_order_release);
            owner_->state_.notify_all();
        }
        explicit operator bool() const noexcept { return owner_ != nullptr; }
        bool Covers(const HostWriteExclusion& gate, const void* data, size_t bytes) const noexcept {
            return owner_ == &gate && gate.IsBoundCovering(data, bytes);
        }
    };

    WriteLease Begin(const void* data, size_t bytes) {
        if (!bytes || (!Overlaps({data, bytes}, ranges_[0]) &&
                       !Overlaps({data, bytes}, ranges_[1]))) return {};

        return BeginTrackedWrite();
    }

    // The caller owns mapping stability and only runs bounded copy work. It
    // restores page protection before release and never waits for guest work,
    // enters host I/O, or acquires an I/O/renderer lock while capture is held.
    CaptureLease TryCapture() noexcept {
        uint32_t idle = 0;
        return state_.compare_exchange_strong(idle, Capturing, std::memory_order_acq_rel)
                   ? CaptureLease(this) : CaptureLease{};
    }

    bool IsBoundCovering(const void* data, size_t bytes) const noexcept {
        if (native_gate_.load(std::memory_order_acquire) != this || !bytes) return false;
        const auto start = reinterpret_cast<uintptr_t>(data);
        for (size_t i = 0; i < ranges_.size(); ++i) {
            const auto begin = reinterpret_cast<uintptr_t>(ranges_[i].data);
            if (start < begin || start - begin >= ranges_[i].bytes) continue;
            const size_t available = ranges_[i].bytes - (start - begin);
            if (bytes <= available) return true;
            const auto& next = ranges_[1 - i];
            const auto next_begin = reinterpret_cast<uintptr_t>(next.data);
            return next_begin > begin && next_begin - begin == ranges_[i].bytes &&
                   bytes - available <= next.bytes;
        }
        return false;
    }

    static WriteLease AdmitNativeStore(const void* data, size_t bytes) {
        auto* gate = native_gate_.load(std::memory_order_acquire);
        return gate ? gate->Begin(data, bytes) : WriteLease{};
    }

    // An original writer may compute its destination internally. Exclude
    // captures for the write itself when the caller has no validated span.
    static WriteLease AdmitUnboundedNativeStore() {
        auto* gate = native_gate_.load(std::memory_order_acquire);
        return gate ? gate->BeginTrackedWrite() : WriteLease{};
    }

private:
    WriteLease BeginTrackedWrite() {
        auto state = state_.load(std::memory_order_acquire);
        for (;;) {
            if (state == Capturing) {
                state_.wait(Capturing, std::memory_order_acquire);
                state = state_.load(std::memory_order_acquire);
                continue;
            }
            if (state == Capturing - 1) throw std::overflow_error("Host-write exclusion count exhausted");
            if (state_.compare_exchange_weak(state, state + 1, std::memory_order_acq_rel)) {
                if (observer_) observer_->BeforeAccess();
                return WriteLease(this);
            }
        }
    }

    static bool Overlaps(Range left, Range right) noexcept {
        const auto a = reinterpret_cast<uintptr_t>(left.data);
        const auto b = reinterpret_cast<uintptr_t>(right.data);
        return a <= b ? b - a < left.bytes : a - b < right.bytes;
    }

    static constexpr uint32_t Capturing = UINT32_MAX;
    static_assert(std::atomic<uint32_t>::is_always_lock_free);
    static inline std::atomic<HostWriteExclusion*> native_gate_{nullptr};
    const std::array<Range, 2> ranges_;
    const DeferredAccessObserver* observer_;
    std::atomic<uint32_t> state_{0};
};

} // namespace temp_recomp
