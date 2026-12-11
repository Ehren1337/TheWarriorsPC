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
    QueuedBankVersion whole_version_{};
    uint64_t whole_gpu_ = 0;
    std::shared_ptr<const void> bounded_program_;
    QueuedBankVersion bounded_version_{};
    uint64_t bounded_gpu_ = 0;

public:
    // Full-bank uploads are byte-for-byte identical across programs using
    // the original binding. The active queue owner/revision proves the bytes.
    uint64_t FindWholeBank(QueuedBankVersion version) const noexcept {
        return version && version == whole_version_ ? whole_gpu_ : 0;
    }

    void RememberWholeBank(QueuedBankVersion version, uint64_t gpu) noexcept {
        whole_version_ = version;
        whole_gpu_ = version ? gpu : 0;
    }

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

    // A bounded layout is a deterministic projection of its immutable
    // program. Keep the owner instead of a pointer to mutable plan storage.
    uint64_t FindBoundedBank(QueuedBankVersion version, const void* program) const noexcept {
        return version && version == bounded_version_ && program == bounded_program_.get() ? bounded_gpu_ : 0;
    }

    template<class Program>
    void RememberBoundedBank(QueuedBankVersion version, const std::shared_ptr<const Program>& program,
                             uint64_t gpu) noexcept {
        if (!version || !program || !gpu) {
            ClearBoundedBank();
            return;
        }
        if (bounded_program_.get() != program.get()) bounded_program_ = program;
        bounded_version_ = version;
        bounded_gpu_ = gpu;
    }

private:
    void ClearBoundedBank() noexcept {
        bounded_program_.reset();
        bounded_version_ = {};
        bounded_gpu_ = 0;
    }

public:
    void Clear() noexcept {
        gpu_ = 0;
        program_.reset();
        layout_ = nullptr;
        version_ = {};
        whole_version_ = {};
        whole_gpu_ = 0;
        ClearBoundedBank();
    }
};

} // namespace temp_recomp
