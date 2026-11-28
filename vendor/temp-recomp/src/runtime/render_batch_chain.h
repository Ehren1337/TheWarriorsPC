#pragma once

#include <utility>

namespace temp_recomp {

// Batches supply their own links. The caller synchronizes access and owns the
// nodes. A batch may belong to one chain at a time.
template <class Batch, Batch* Batch::*Link>
class RenderBatchChain {
public:
    RenderBatchChain() = default;
    RenderBatchChain(const RenderBatchChain&) = delete;
    RenderBatchChain& operator=(const RenderBatchChain&) = delete;

    Batch* Front() const noexcept { return first_; }
    bool Empty() const noexcept { return !first_; }

    void PushBack(Batch* batch) noexcept {
        batch->*Link = nullptr;
        if (last_) last_->*Link = batch;
        else first_ = batch;
        last_ = batch;
    }

    void PushFront(Batch* batch) noexcept {
        batch->*Link = first_;
        first_ = batch;
        if (!last_) last_ = batch;
    }

    Batch* PopFront() noexcept {
        if (!first_) return nullptr;
        Batch* batch = first_;
        first_ = std::exchange(batch->*Link, nullptr);
        if (!first_) last_ = nullptr;
        return batch;
    }

    void Swap(RenderBatchChain& other) noexcept {
        std::swap(first_, other.first_);
        std::swap(last_, other.last_);
    }

private:
    Batch* first_ = nullptr;
    Batch* last_ = nullptr;
};

} // namespace temp_recomp
