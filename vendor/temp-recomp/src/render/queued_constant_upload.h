#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>

namespace temp_recomp {

struct QueuedBankVersion {
    uint64_t owner = 0;
    uint64_t revision = 0;

    explicit operator bool() const noexcept { return owner && revision; }
    bool operator==(const QueuedBankVersion&) const noexcept = default;
};

// Bound to the actual consumer-owned bank on the queue worker. Only accepted,
// intersecting state writes invalidate the current version. A different worker
// or bank cannot inherit a cached binding through an address being recycled.
class ScopedQueuedBank {
    inline static std::atomic<uint64_t> next_owner_{1};
    inline static thread_local ScopedQueuedBank* active_ = nullptr;
    const void* bank_;
    ScopedQueuedBank* previous_;
    QueuedBankVersion version_;

    static uint64_t NextOwner() noexcept {
        auto next = next_owner_.load(std::memory_order_relaxed);
        while (next != std::numeric_limits<uint64_t>::max()) {
            if (next_owner_.compare_exchange_weak(next, next + 1, std::memory_order_relaxed))
                return next;
        }
        return 0;
    }

public:
    explicit ScopedQueuedBank(const void* bank) noexcept
        : bank_(bank), previous_(active_), version_{bank ? NextOwner() : 0, 1} {
        if (bank_) active_ = this;
    }
    ~ScopedQueuedBank() { if (bank_) active_ = previous_; }
    ScopedQueuedBank(const ScopedQueuedBank&) = delete;
    ScopedQueuedBank& operator=(const ScopedQueuedBank&) = delete;

    static QueuedBankVersion Read(const void* bank) noexcept {
        return active_ && active_->bank_ == bank ? active_->version_ : QueuedBankVersion{};
    }
    static void Invalidate(const void* bank) noexcept {
        if (active_ && active_->bank_ == bank && active_->version_.revision)
            ++active_->version_.revision;
    }

    static constexpr bool Intersects(size_t first, size_t length, size_t offset, size_t bytes) noexcept {
        if (!length || !bytes) return false;
        return offset < first ? first - offset < bytes : offset - first < length;
    }
};

// The renderer clears this binding before any recorded bytes become reusable.
// Keeping the immutable program owner prevents a recycled layout address from
// validating an earlier upload.
class QueuedConstantUpload {
    std::shared_ptr<const void> program_;
    const void* layout_ = nullptr;
    QueuedBankVersion version_{};
    uint64_t gpu_ = 0;

public:
    uint64_t Find(QueuedBankVersion version, const void* program, const void* layout) const noexcept {
        return version && version == version_ && program == program_.get() && layout == layout_ ? gpu_ : 0;
    }

    void Remember(QueuedBankVersion version, const std::shared_ptr<const void>& program,
                  const void* layout, uint64_t gpu) noexcept {
        if (!version || !program || !layout || !gpu) {
            Clear();
            return;
        }
        program_ = program;
        version_ = version;
        layout_ = layout;
        gpu_ = gpu;
    }

    void Clear() noexcept {
        gpu_ = 0;
        program_.reset();
        layout_ = nullptr;
        version_ = {};
    }
};

} // namespace temp_recomp
