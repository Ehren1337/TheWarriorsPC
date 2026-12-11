#pragma once

// Evolved from this project's bundled runtime/gpu/queued_gpu_work_markers.h.
// The original binding code keeps the license of vendor/licenses/XboxXBERecomp/LICENSE.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace temp_recomp {

// The producer serializes reservations and retirement. The renderer borrows
// each slot through publication; the queue owner joins the renderer on exit.
template <class Marker>
class NativeGpuMarkerBindings final {
public:
    static constexpr size_t Capacity = 256;
    static constexpr uint64_t FirstDomain = uint64_t(1) << 32;

    class Binding {
        friend class NativeGpuMarkerBindings;
        Marker native_{};
        enum class Publication : uint8_t { Empty, Notify, Bound };
        std::atomic<Publication> publication_{Publication::Empty};

        void Recycle() noexcept {
            native_ = {};
            publication_.store(Publication::Empty, std::memory_order_relaxed);
        }

    public:
        bool Ready() const noexcept {
            return publication_.load(std::memory_order_acquire) == Publication::Bound;
        }

        // Register under the queue's wait mutex, then wait on Ready().
        // A publisher racing this compare/exchange either sees Notify or
        // has already made the binding observable to the waiting producer.
        void RequestWakeOnPublication() noexcept {
            auto expected = Publication::Empty;
            publication_.compare_exchange_strong(expected, Publication::Notify,
                                                 std::memory_order_acq_rel);
        }

        bool Publish(Marker native) {
            if (Ready()) throw std::logic_error("GPU work marker bound twice");
            native_ = native;
            // This is the renderer's last access to the borrowed binding.
            return publication_.exchange(Publication::Bound, std::memory_order_acq_rel) ==
                   Publication::Notify;
        }

        Marker Native() const {
            if (!Ready()) throw std::logic_error("GPU work marker not bound");
            return native_;
        }
    };

    struct Reservation { Marker marker; Binding* binding; };
    struct Lookup { Binding* binding = nullptr; Marker native{}; bool retired = false; };

private:
    struct Entry { Marker marker{}; Binding binding; };
    std::array<Entry, Capacity> entries_{};
    size_t head_ = 0;
    size_t count_ = 0;
    uint64_t serial_ = FirstDomain;
    uint64_t retired_ = FirstDomain;
    Marker retired_native_{};

public:
    size_t Size() const noexcept { return count_; }
    bool Full() const noexcept { return count_ == Capacity; }

    Marker Oldest() const {
        if (!count_) throw std::logic_error("No queued GPU work marker");
        return entries_[head_].marker;
    }

    // Prepare and commit are consecutive operations on the serialized
    // producer. The renderer only borrows a slot after its batch is linked.
    Reservation PrepareReservation() {
        if (Full()) throw std::length_error("Queued GPU work marker capacity");
        if (serial_ == UINT64_MAX) throw std::overflow_error("GPU work marker identity exhausted");
        auto& entry = entries_[(head_ + count_) % Capacity];
        return {Marker{serial_ + 1}, &entry.binding};
    }

    void CommitReservation(Reservation reservation) noexcept {
        assert(!Full() && serial_ != UINT64_MAX && reservation.marker.value == serial_ + 1);
        auto& entry = entries_[(head_ + count_) % Capacity];
        assert(reservation.binding == &entry.binding && !entry.marker.value);
        entry.marker = reservation.marker;
        serial_ = reservation.marker.value;
        ++count_;
    }

    Lookup Resolve(Marker marker) {
        if (marker.value <= FirstDomain || marker.value > serial_)
            throw std::invalid_argument("Unknown queued GPU work marker");
        if (marker.value <= retired_) return {nullptr, retired_native_, true};
        // Pending IDs are contiguous from the oldest entry to serial_.
        const auto offset = marker.value - (retired_ + 1);
        if (offset >= count_) throw std::logic_error("Queued GPU work marker binding lost");
        auto& entry = entries_[(head_ + size_t(offset)) % Capacity];
        if (entry.marker.value != marker.value) throw std::logic_error("Queued GPU work marker binding moved");
        return {&entry.binding, {}, false};
    }

    // The caller has observed real GPU completion. Renderer FIFO publication
    // makes the selected binding's acquire also order every earlier binding.
    void CompletePrefix(Marker marker) {
        auto entry = Resolve(marker);
        if (entry.retired) return;
        const auto native = entry.binding->Native();
        while (count_ && entries_[head_].marker.value <= marker.value) {
            entries_[head_].binding.Recycle();
            entries_[head_].marker = {};
            head_ = (head_ + 1) % Capacity;
            --count_;
        }
        retired_ = marker.value;
        retired_native_ = native;
    }
};

} // namespace temp_recomp
