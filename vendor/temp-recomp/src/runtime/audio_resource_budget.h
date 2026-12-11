#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace temp_recomp {

// Backend-owned logical capacity, not a process-memory or hardware-usage meter.
// The adapter supplies its supported limits and charges actual owned resources.
struct AudioResourceAmounts {
    uint32_t voices_2d = 0;
    uint32_t voices_3d = 0;
    uint32_t buffer_pages = 0;
    uint64_t allocated_bytes = 0;
    friend bool operator==(const AudioResourceAmounts&, const AudioResourceAmounts&) = default;
};

class AudioResourceLease;

// Callers serialize access with the same lock as their voice/resource owners.
// No allocation, cache, operating-system API or recompilation backend dependency.
class AudioResourceBudget {
public:
    explicit AudioResourceBudget(AudioResourceAmounts limits) noexcept : limits_(limits) {}
    AudioResourceBudget(const AudioResourceBudget&) = delete;
    AudioResourceBudget& operator=(const AudioResourceBudget&) = delete;
    ~AudioResourceBudget() { assert(owners_ == 0); }

    AudioResourceAmounts available() const noexcept {
        return {limits_.voices_2d - used_.voices_2d, limits_.voices_3d - used_.voices_3d,
                limits_.buffer_pages - used_.buffer_pages, limits_.allocated_bytes - used_.allocated_bytes};
    }
    AudioResourceAmounts used() const noexcept { return used_; }

private:
    friend class AudioResourceLease;
    bool can_replace(AudioResourceAmounts held, AudioResourceAmounts wanted) const noexcept {
        // Subtract the current owner's claim before checking its replacement;
        // a failure leaves both that claim and all other owners unchanged.
        return wanted.voices_2d <= limits_.voices_2d - (used_.voices_2d - held.voices_2d) &&
               wanted.voices_3d <= limits_.voices_3d - (used_.voices_3d - held.voices_3d) &&
               wanted.buffer_pages <= limits_.buffer_pages - (used_.buffer_pages - held.buffer_pages) &&
               wanted.allocated_bytes <= limits_.allocated_bytes - (used_.allocated_bytes - held.allocated_bytes);
    }
    void remove(AudioResourceAmounts held) noexcept {
        assert(held.voices_2d <= used_.voices_2d && held.voices_3d <= used_.voices_3d &&
               held.buffer_pages <= used_.buffer_pages && held.allocated_bytes <= used_.allocated_bytes);
        used_.voices_2d -= held.voices_2d;
        used_.voices_3d -= held.voices_3d;
        used_.buffer_pages -= held.buffer_pages;
        used_.allocated_bytes -= held.allocated_bytes;
    }
    void add(AudioResourceAmounts wanted) noexcept {
        used_.voices_2d += wanted.voices_2d;
        used_.voices_3d += wanted.voices_3d;
        used_.buffer_pages += wanted.buffer_pages;
        used_.allocated_bytes += wanted.allocated_bytes;
    }
    const AudioResourceAmounts limits_;
    AudioResourceAmounts used_{};
    uint64_t owners_ = 0;
};

// A claim follows its unique owner through moves and returns on destruction.
// Its budget must outlive the lease, including leases with an empty claim.
class AudioResourceLease {
public:
    AudioResourceLease() noexcept = default;
    AudioResourceLease(const AudioResourceLease&) = delete;
    AudioResourceLease& operator=(const AudioResourceLease&) = delete;
    AudioResourceLease(AudioResourceLease&& other) noexcept
        : budget_(std::exchange(other.budget_, nullptr)), amounts_(std::exchange(other.amounts_, {})) {}
    AudioResourceLease& operator=(AudioResourceLease&& other) noexcept {
        if (this != &other) {
            reset();
            budget_ = std::exchange(other.budget_, nullptr);
            amounts_ = std::exchange(other.amounts_, {});
        }
        return *this;
    }
    ~AudioResourceLease() { reset(); }

    bool try_replace(AudioResourceBudget& budget, AudioResourceAmounts wanted) noexcept {
        if (budget_ && budget_ != &budget) return false;
        if (!budget.can_replace(amounts_, wanted)) return false;
        if (!budget_) { budget_ = &budget; ++budget.owners_; }
        budget.remove(amounts_);
        budget.add(wanted);
        amounts_ = wanted;
        return true;
    }
    void reset() noexcept {
        if (!budget_) return;
        budget_->remove(amounts_);
        assert(budget_->owners_);
        --budget_->owners_;
        budget_ = nullptr;
        amounts_ = {};
    }
    AudioResourceAmounts amounts() const noexcept { return amounts_; }

private:
    AudioResourceBudget* budget_ = nullptr;
    AudioResourceAmounts amounts_{};
};

// One logical hardware voice carries two channels; a mix input uses one slot.
// Invalid zero-channel input is left for the adapter to reject or normalize.
constexpr uint32_t AudioVoiceSlots(uint16_t channels, bool mix_input) noexcept {
    return mix_input ? 1u : (uint32_t(channels) + 1u) / 2u;
}

// Publish the existing four-word, 32-bit device-capability boundary. The final
// word has the original modulo-2^32 width; it is not a whole-process RAM meter.
// The adapter supplies readiness and the real guest-store operation. A failed
// store propagates; success is returned only after all four stores complete.
template<class WriteWord>
uint32_t PublishAudioCapabilities(const AudioResourceBudget& budget, bool ready, WriteWord&& write) {
    if (!ready) return 0x80004005u;
    const auto free = budget.available();
    const auto used = budget.used();
    write(0u, free.voices_2d);
    write(4u, free.voices_3d);
    write(8u, free.buffer_pages);
    write(12u, uint32_t(used.allocated_bytes));
    return 0;
}

// The guest pages a buffer's hardware voice reads: a page-aligned start and a
// page count. No pages is no run.
struct AudioPageRun {
    uint32_t base = 0;
    uint32_t pages = 0;
    friend bool operator==(const AudioPageRun&, const AudioPageRun&) = default;
};

class AudioPageRuns;

// One buffer's reference to a mapped run. The run's pages return to the budget
// with its last reference. The runs must outlive their references.
class AudioPageRef {
public:
    AudioPageRef() noexcept = default;
    AudioPageRef(const AudioPageRef&) = delete;
    AudioPageRef& operator=(const AudioPageRef&) = delete;
    AudioPageRef(AudioPageRef&& other) noexcept
        : runs_(std::exchange(other.runs_, nullptr)), run_(std::exchange(other.run_, {})) {}
    AudioPageRef& operator=(AudioPageRef&& other) noexcept {
        if (this != &other) {
            reset();
            runs_ = std::exchange(other.runs_, nullptr);
            run_ = std::exchange(other.run_, {});
        }
        return *this;
    }
    ~AudioPageRef() { reset(); }
    AudioPageRun run() const noexcept { return run_; }
    inline void reset() noexcept;
private:
    friend class AudioPageRuns;
    AudioPageRuns* runs_ = nullptr;
    AudioPageRun run_{};
};

// The original library's buffer page table maps a run once: a buffer whose
// page-aligned start and page count match a mapped run takes a reference to it
// instead of new pages (one wave bank under many voices). Callers serialize
// access with the budget's lock; the budget must outlive the runs.
class AudioPageRuns {
public:
    explicit AudioPageRuns(AudioResourceBudget& budget) noexcept : budget_(budget) {}
    AudioPageRuns(const AudioPageRuns&) = delete;
    AudioPageRuns& operator=(const AudioPageRuns&) = delete;
    ~AudioPageRuns() { assert(entries_.empty()); }

    // Whether the budget has the pages for `ref` to hold `next` in place of its run.
    bool can_replace(const AudioPageRef& ref, AudioPageRun next) const noexcept {
        if (!next.pages || find(next) != entries_.size()) return true;
        const size_t held = ref.runs_ == this ? find(ref.run_) : entries_.size();
        const uint64_t freed = held != entries_.size() && entries_[held].refs == 1 ? entries_[held].run.pages : 0;
        return next.pages <= budget_.available().buffer_pages + freed;
    }
    // Moves `ref` to `next`. False leaves it unchanged. Throws only when the
    // table cannot grow.
    bool replace(AudioPageRef& ref, AudioPageRun next) {
        if (ref.runs_ == this && ref.run_ == next) return true;
        if (!can_replace(ref, next)) return false;
        entries_.reserve(entries_.size() + 1);
        ref.reset();
        if (!next.pages) return true;
        size_t at = find(next);
        if (at == entries_.size()) {
            AudioResourceLease lease;
            if (!lease.try_replace(budget_, {0, 0, next.pages, 0}))
                throw std::logic_error("Native sound page run lost its pages");
            entries_.push_back({next, 0, std::move(lease)});
        }
        ++entries_[at].refs;
        ref.runs_ = this;
        ref.run_ = next;
        return true;
    }
    size_t size() const noexcept { return entries_.size(); }

private:
    friend class AudioPageRef;
    struct Entry {
        AudioPageRun run;
        uint32_t refs;
        AudioResourceLease lease;
    };
    size_t find(AudioPageRun run) const noexcept {
        for (size_t i = 0; i < entries_.size(); ++i)
            if (entries_[i].run == run) return i;
        return entries_.size();
    }
    void release(AudioPageRun run) noexcept {
        const size_t at = find(run);
        assert(at != entries_.size() && entries_[at].refs);
        if (--entries_[at].refs) return;
        if (at + 1 != entries_.size()) entries_[at] = std::move(entries_.back());
        entries_.pop_back();
    }
    AudioResourceBudget& budget_;
    std::vector<Entry> entries_;
};

inline void AudioPageRef::reset() noexcept {
    if (runs_) runs_->release(run_);
    runs_ = nullptr;
    run_ = {};
}

} // namespace temp_recomp
