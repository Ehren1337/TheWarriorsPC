// Immutable per-batch ranges in an existing mapped native upload arena.
#pragma once

#include "d3d12_upload.h"
#include <algorithm>
#include <array>
#include <bit>
#include <mutex>
#include <span>

namespace temp_recomp {

class D3D12ProducerUploadPages {
    friend class D3D12SharedUploadArena;
    static constexpr uint32_t MaxPages = 8;
    static constexpr uint32_t MaxRanges = 8;

    enum class State { Free, Filling, Queued, Recording };
    struct Range {
        uint64_t generation = 0;
        uint32_t offset = 0, bytes = 0;
        State state = State::Free;
    };
    struct Page {
        std::array<Range, MaxRanges> ranges{};
        uint64_t fence = 0;
        uint32_t cursor = 0, live = 0;

        uint32_t Vacant() const noexcept {
            for (uint32_t i = 0; i < ranges.size(); ++i)
                if (ranges[i].state == State::Free) return i;
            return MaxRanges;
        }
        bool Idle(uint64_t completed) const noexcept { return !live && fence <= completed; }
    };

public:
    struct Ticket {
        const D3D12ProducerUploadPages* owner = nullptr;
        uint32_t page = MaxPages, range = MaxRanges;
        uint64_t generation = 0;
    };

    // One producer owns the writable suffix until publication. Previously
    // published ranges on the same page are immutable, even while the GPU runs.
    class Writer {
        friend class D3D12ProducerUploadPages;
        Ticket ticket_;
        uint8_t* cpu_ = nullptr;
        uint32_t base_ = 0, capacity_ = 0, used_ = 0;

    public:
        Writer() = default;
        Writer(const Writer&) = delete;
        Writer& operator=(const Writer&) = delete;

        std::span<uint8_t> Reserve(uint32_t bytes, uint32_t alignment, uint32_t& offset) noexcept {
            if (!cpu_ || !bytes || !std::has_single_bit(alignment) || alignment > 256)
                return {};
            const uint64_t start = ((uint64_t(base_) + used_ + alignment - 1) & ~uint64_t(alignment - 1)) - base_;
            if (start > capacity_ || bytes > capacity_ - start) return {};
            offset = uint32_t(start);
            used_ = offset + bytes;
            return {cpu_ + offset, bytes};
        }
    };

    // Only GPU addresses reach the recorder. An individual batch can span
    // several command lists and has its own last-use fence.
    class Reader {
        friend class D3D12ProducerUploadPages;
        Ticket ticket_;
        D3D12_GPU_VIRTUAL_ADDRESS gpu_ = 0;
        uint64_t last_fence_ = 0;
        uint32_t bytes_ = 0;
        bool pending_ = false;

    public:
        Reader() = default;
        Reader(const Reader&) = delete;
        Reader& operator=(const Reader&) = delete;

        D3D12_GPU_VIRTUAL_ADDRESS Resolve(uint32_t offset, uint32_t bytes, uint32_t alignment) noexcept {
            if (!gpu_ || !bytes || offset > bytes_ || bytes > bytes_ - offset ||
                !std::has_single_bit(alignment) || alignment > 256 || ((gpu_ + offset) & (alignment - 1)))
                return 0;
            pending_ = true;
            return gpu_ + offset;
        }

        bool Pending() const noexcept { return pending_; }

        bool Submitted(uint64_t fence) noexcept {
            if (!pending_ || fence <= last_fence_ || fence == UINT64_MAX) return false;
            last_fence_ = fence;
            pending_ = false;
            return true;
        }

        // Call only after the actual command list discards its pending use.
        void DiscardedList() noexcept { pending_ = false; }
    };

private:
    std::mutex lock_;
    std::array<Page, MaxPages> slots_{};
    D3D12UploadSlice base_{};
    Microsoft::WRL::ComPtr<ID3D12Fence> completion_;
    uint64_t next_generation_ = 0, completed_ = 0;
    uint32_t count_ = 0, page_bytes_ = 0, open_page_ = MaxPages;
    bool filling_ = false;

    Range* Match(Ticket ticket, State state) noexcept {
        if (ticket.owner != this || ticket.page >= count_ || ticket.range >= MaxRanges) return nullptr;
        auto& range = slots_[ticket.page].ranges[ticket.range];
        return range.generation == ticket.generation && range.state == state ? &range : nullptr;
    }

    void Retire(Ticket ticket, Range& range, uint64_t fence = 0) noexcept {
        auto& page = slots_[ticket.page];
        page.fence = std::max(page.fence, fence);
        --page.live;
        range = {};
    }

    void CloseOpenPage() noexcept {
        if (open_page_ == MaxPages) return;
        open_page_ = MaxPages;
    }

    bool Attach(D3D12UploadSlice storage, uint32_t bytes, uint32_t page_bytes, ID3D12Fence* completion) {
        std::lock_guard guard(lock_);
        if (base_.res || !storage.res || !storage.cpu || !storage.gpu || storage.gpu % 256 ||
            !page_bytes || page_bytes % 256 || !bytes || bytes % page_bytes || bytes / page_bytes > MaxPages ||
            storage.gpu > UINT64_MAX - bytes)
            return false;
        const auto width = storage.res->GetDesc().Width;
        const auto address = storage.res->GetGPUVirtualAddress();
        if (storage.off > width || bytes > width - storage.off ||
            address > UINT64_MAX - storage.off || storage.gpu != address + storage.off)
            return false;
        base_ = storage;
        completion_ = completion;
        count_ = bytes / page_bytes;
        page_bytes_ = page_bytes;
        return true;
    }

public:
    // Minimum is a capacity hint, not a commitment. An oversized or contended
    // request leaves no exposed slice and can use the normal CPU snapshot.
    bool TryAcquire(Writer& writer, uint32_t minimum = 1, bool append = false) noexcept {
        if (writer.cpu_) return false;
        std::unique_lock guard(lock_, std::try_to_lock);
        if (!guard || filling_ || !minimum || minimum > page_bytes_ || !count_ || next_generation_ == UINT64_MAX)
            return false;

        uint32_t index = open_page_;
        uint32_t range_slot = MaxRanges, offset = 0;
        if (append && index != MaxPages) {
            auto& current = slots_[index];
            const uint64_t aligned = (uint64_t(current.cursor) + 15) & ~uint64_t(15);
            if (aligned + minimum <= page_bytes_) {
                range_slot = current.Vacant();
                offset = uint32_t(aligned);
            }
        }
        if (range_slot == MaxRanges) {
            CloseOpenPage();
            index = 0;
            while (index != count_ && !slots_[index].Idle(completed_)) ++index;
            if (index == count_ && completion_) {
                // A page can be reusable before the renderer refreshes its
                // completion floor. Poll only if a page has no live owners.
                const auto end = slots_.begin() + count_;
                if (std::any_of(slots_.begin(), end, [](const Page& page) { return page.live == 0; })) {
                    const auto observed = completion_->GetCompletedValue();
                    if (observed != UINT64_MAX && observed > completed_) {
                        completed_ = observed;
                        index = 0;
                        while (index != count_ && !slots_[index].Idle(completed_)) ++index;
                    }
                }
            }
            if (index == count_) return false;
            slots_[index] = {};
            if (append) open_page_ = index;
            range_slot = 0;
            offset = 0;
        }

        auto& page = slots_[index];
        const Ticket ticket{this, index, range_slot, ++next_generation_};
        page.ranges[range_slot] = {ticket.generation, offset, 0, State::Filling};
        ++page.live;
        filling_ = true;
        writer.ticket_ = ticket;
        writer.cpu_ = base_.cpu + size_t(index) * page_bytes_ + offset;
        writer.base_ = offset;
        writer.capacity_ = page_bytes_ - offset;
        writer.used_ = 0;
        return true;
    }

    bool Publish(Writer& writer, Ticket& output) noexcept {
        if (!writer.cpu_ || !writer.used_ || output.generation) return false;
        std::lock_guard guard(lock_);
        auto* range = Match(writer.ticket_, State::Filling);
        if (!range) return false;
        range->state = State::Queued;
        range->bytes = writer.used_;
        slots_[writer.ticket_.page].cursor = range->offset + range->bytes;
        output = writer.ticket_;
        writer.cpu_ = nullptr;
        filling_ = false;
        return true;
    }

    bool Cancel(Writer& writer) noexcept {
        std::lock_guard guard(lock_);
        auto* range = writer.cpu_ ? Match(writer.ticket_, State::Filling) : nullptr;
        if (!range) return false;
        Retire(writer.ticket_, *range);
        writer.cpu_ = nullptr;
        filling_ = false;
        return true;
    }

    bool Cancel(Ticket& ticket) noexcept {
        std::lock_guard guard(lock_);
        auto* range = Match(ticket, State::Queued);
        if (!range) return false;
        Retire(ticket, *range);
        ticket = {};
        return true;
    }

    bool Take(Ticket& ticket, Reader& reader) noexcept {
        if (reader.gpu_) return false;
        std::lock_guard guard(lock_);
        auto* range = Match(ticket, State::Queued);
        if (!range) return false;
        range->state = State::Recording;
        reader.ticket_ = ticket;
        reader.gpu_ = base_.gpu + size_t(ticket.page) * page_bytes_ + range->offset;
        reader.last_fence_ = 0;
        reader.bytes_ = range->bytes;
        reader.pending_ = false;
        ticket = {};
        return true;
    }

    bool Finish(Reader& reader) noexcept {
        if (!reader.gpu_ || reader.pending_) return false;
        std::lock_guard guard(lock_);
        auto* range = Match(reader.ticket_, State::Recording);
        if (!range) return false;
        Retire(reader.ticket_, *range, reader.last_fence_);
        reader.gpu_ = 0;
        return true;
    }

    bool Observe(uint64_t completed) noexcept {
        if (completed == UINT64_MAX) return false;
        std::lock_guard guard(lock_);
        completed_ = std::max(completed_, completed);
        return true;
    }

private:
    bool Detach() noexcept {
        std::lock_guard guard(lock_);
        if (!base_.res || std::any_of(slots_.begin(), slots_.end(),
            [&](const auto& page) { return !page.Idle(completed_); }))
            return false;
        slots_ = {};
        base_ = {};
        completion_.Reset();
        count_ = 0;
        completed_ = 0;
        open_page_ = MaxPages;
        return true;
    }
};

} // namespace temp_recomp
