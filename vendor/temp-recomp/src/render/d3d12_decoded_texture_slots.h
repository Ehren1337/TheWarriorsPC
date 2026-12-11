#pragma once

#include "d3d12_texture_array.h"

#include <array>
#include <span>

namespace temp_recomp {

// One device, recording thread and ordered queue. Returned views are for the
// current recording only. The caller seals that recording with its real queue
// fence. An immutable Source carries CPU-side metadata for recording.
// Record retains the native resources used by the commands it emits.
template<class Source, size_t Count>
class D3D12DecodedTextureSlots {
    static_assert(Count > 0);
    using Slice = D3D12TextureArray::Slice;

    struct Entry {
        std::shared_ptr<Slice> slice;
        uint64_t fence = 0;
        uint64_t last_used = 0;
        bool pending = false;
    };
    struct SourceKey {
        const Source* address = nullptr;
        std::weak_ptr<const Source> owner;

        bool Matches(const std::shared_ptr<const Source>& source) const noexcept {
            return address == source.get() && !owner.owner_before(source) && !source.owner_before(owner);
        }
    };
    std::array<Entry, Count> entries_{};
    std::array<SourceKey, Count> sources_{};
    uint64_t submission_ = 0;
    uint64_t sequence_ = 0;
    size_t active_ = 0;

    // The larger pool can remember a few identities that the smaller pool
    // evicts. Weak references never retain the encoded bytes or GPU pages.
    struct Eviction {
        std::weak_ptr<const Source> source;
        uint64_t used = 0;
    };
    std::array<Eviction, Count> evictions_{};
    size_t eviction_count_ = 0;

    size_t OldestEviction() const noexcept {
        size_t oldest = 0;
        for (size_t i = 1; i < eviction_count_; ++i)
            if (evictions_[i].used < evictions_[oldest].used) oldest = i;
        return oldest;
    }

    size_t FindEviction(const std::shared_ptr<const Source>& source) const noexcept {
        for (size_t i = 0; i < eviction_count_; ++i)
            if (evictions_[i].source.lock() == source) return i;
        return eviction_count_;
    }

    void ForgetEviction(size_t index) noexcept {
        --eviction_count_;
        if (index != eviction_count_) evictions_[index] = std::move(evictions_[eviction_count_]);
        evictions_[eviction_count_] = {};
    }

    void RememberEviction(const std::weak_ptr<const Source>& source, uint64_t used) noexcept {
        const size_t limit = Count - active_;
        if (!limit || source.expired()) return;
        if (eviction_count_ < limit) {
            evictions_[eviction_count_++] = {source, used};
        } else {
            const auto oldest = OldestEviction();
            if (used > evictions_[oldest].used) evictions_[oldest] = {source, used};
        }
    }

    static bool SameSlice(const Slice& a, const Slice& b) noexcept {
        return &a.ResourceForSlice() == &b.ResourceForSlice() && a.Index() == b.Index();
    }

    bool AppendSlots(std::span<std::shared_ptr<Slice>> slices) noexcept {
        if (slices.empty() || slices.size() > Count - active_) return false;
        for (size_t i = 0; i < slices.size(); ++i) {
            if (!slices[i]) return false;
            for (size_t j = 0; j < active_; ++j)
                if (SameSlice(*slices[i], *entries_[j].slice)) return false;
            for (size_t j = 0; j < i; ++j)
                if (SameSlice(*slices[i], *slices[j])) return false;
        }
        for (auto& slice : slices) entries_[active_++].slice = std::move(slice);
        while (eviction_count_ > Count - active_) ForgetEviction(OldestEviction());
        return true;
    }

public:
    using SlotPair = std::array<std::shared_ptr<Slice>, 2>;

private:
    struct FixedCapacity {
        SlotPair operator()(bool) const noexcept { return {}; }
    };

public:
    D3D12DecodedTextureSlots() = default;
    D3D12DecodedTextureSlots(const D3D12DecodedTextureSlots&) = delete;
    D3D12DecodedTextureSlots& operator=(const D3D12DecodedTextureSlots&) = delete;

    bool Initialize(std::array<std::shared_ptr<Slice>, Count> slices) noexcept {
        return InitializePrefix(slices);
    }

    bool InitializePrefix(std::span<std::shared_ptr<Slice>> slices) noexcept {
        return !active_ && AppendSlots(slices);
    }

    size_t Capacity() const noexcept { return active_; }

    // A refused or failed callback records no commands. Validate and reserve
    // descriptors before touching the output, then emit only non-failing
    // commands. S_FALSE allows the caller's ordinary texture path. Grow
    // receives true for fence pressure and false for a repeat eviction.
    template<class Record, class Grow = FixedCapacity>
    HRESULT Bind(const std::shared_ptr<const Source>& source, uint64_t completed,
                 Slice*& output, Record record, Grow grow = {}) {
        output = nullptr;
        if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
        if (!source || !active_) return E_INVALIDARG;
        if (sequence_ == UINT64_MAX) return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);

        // Binding an existing immutable decode only updates its usage.
        // Fence and eviction searches apply when writing a different source.
        for (size_t index = 0; index < active_; ++index) {
            if (!sources_[index].Matches(source)) continue;
            auto& entry = entries_[index];
            entry.pending = true;
            entry.last_used = ++sequence_;
            output = entry.slice.get();
            return S_OK;
        }

        Entry* available = nullptr;
        for (auto& entry : std::span(entries_).first(active_)) {
            if (!entry.pending && entry.fence <= completed &&
                (!available || entry.last_used < available->last_used)) available = &entry;
        }

        const auto evicted = FindEviction(source);
        if (Count - active_ >= SlotPair{}.size() &&
            (!available || (available->last_used && evicted != eviction_count_))) {
            // The caller may postpone fence-pressure growth until after it
            // refreshes the completed fence. An empty pair keeps the old path.
            const size_t first = active_;
            auto additions = grow(available == nullptr);
            if (additions.front() && AppendSlots(additions)) available = &entries_[first];
        }
        if (!available) return S_FALSE;
        const auto result = record(*available->slice, *source);
        if (result != S_OK) return result;

        const size_t index = static_cast<size_t>(available - entries_.data());
        const auto previous = FindEviction(source);
        if (previous != eviction_count_) ForgetEviction(previous);
        RememberEviction(sources_[index].owner, available->last_used);
        sources_[index] = {source.get(), source};
        available->pending = true;
        available->last_used = ++sequence_;
        output = available->slice.get();
        return S_OK;
    }

    bool Seal(uint64_t fence) noexcept {
        if (fence <= submission_ || fence == UINT64_MAX) return false;
        submission_ = fence;
        for (auto& entry : std::span(entries_).first(active_)) {
            if (!entry.pending) continue;
            entry.fence = fence;
            entry.pending = false;
        }
        return true;
    }
};

} // namespace temp_recomp
