// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// One clock for the paced display and the refreshes a title counts, as the console has:
// a blank, the flip, then the title goes on. With two free timers the title's look at
// the count can fall right on a blank, and frames then count zero or two of them.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>

namespace temp_recomp {

class DisplayPhase {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::nanoseconds kLead = std::chrono::milliseconds(2);      // blank to flip
    static constexpr std::chrono::nanoseconds kStep = std::chrono::microseconds(100);    // at most, a blank
    static constexpr std::chrono::nanoseconds kRecent = std::chrono::milliseconds(100);
    static constexpr std::chrono::nanoseconds kFlipAhead = std::chrono::milliseconds(3);  // a held flip to its blank

    // The refreshes a second the title was told its display has
    void Refreshes(uint32_t rate) noexcept { rate_.store(rate, std::memory_order_relaxed); }
    uint32_t Refreshes() const noexcept { return rate_.load(std::memory_order_relaxed); }
    std::chrono::nanoseconds Period() const noexcept { return std::chrono::nanoseconds(1'000'000'000 / Refreshes()); }

    // The frame cap waited for this time before it let a frame through. Late frames
    // say nothing: following them would slow the title's clock down with the picture.
    void Shown(Clock::time_point before, Clock::time_point target, uint32_t cap) noexcept {
        if (cap && Refreshes() % cap == 0 && target > before)
            shown_.store(target.time_since_epoch().count(), std::memory_order_relaxed);
    }
    // Whether the title's presentation interval shows a frame at a blank. Without
    // D3DPRESENT_INTERVAL_IMMEDIATE (0x80000000) the console flips a swap at the
    // first blank after it, whenever the title called it.
    void ShowsAtBlank(bool shows) noexcept { at_blank_.store(shows, std::memory_order_relaxed); }
    // A blank the title is told of; it is published before the title can see it.
    void Blank(Clock::time_point at) noexcept {
        blank_.store(at.time_since_epoch().count(), std::memory_order_release);
    }
    // The earliest flip for a swap called at `now`, the console's flip at the blank that comes next. It is
    // kFlipAhead before that blank: the console's flip holds only the GPU, here it holds the renderer, and
    // what the title queues behind it (asking whether the GPU is done) must be answered before the title
    // sees the blank. None (the epoch) when the title shows frames at once or blanks stopped.
    Clock::time_point FlipAfter(Clock::time_point now) const noexcept {
        if (!at_blank_.load(std::memory_order_relaxed)) return {};
        const auto blank = Clock::time_point(Clock::duration(blank_.load(std::memory_order_acquire)));
        if (blank == Clock::time_point{} || now - blank > kRecent || blank > now) return {};
        return blank + Period() - kFlipAhead;
    }
    // The frame cap takes the flip of the frame it lets through next from the renderer.
    void NextFlip(Clock::time_point flip) noexcept {
        next_flip_.store(flip.time_since_epoch().count(), std::memory_order_relaxed);
    }
    Clock::time_point TakeNextFlip() noexcept {
        return Clock::time_point(Clock::duration(next_flip_.exchange(0, std::memory_order_relaxed)));
    }

    // How far to move a blank due at `next`
    std::chrono::nanoseconds Correction(Clock::time_point next) const noexcept {
        const auto shown = Clock::time_point(Clock::duration(shown_.load(std::memory_order_relaxed)));
        if (shown == Clock::time_point{} || next - shown > kRecent || shown - next > kRecent) return {};
        const auto period = Period();
        auto error = std::chrono::nanoseconds(shown - kLead - next) % period;
        if (error > period / 2) error -= period;
        if (error < -period / 2) error += period;
        return std::clamp(error, -kStep, kStep);
    }

private:
    std::atomic<Clock::rep> shown_{0}, blank_{0}, next_flip_{0};
    std::atomic<uint32_t> rate_{60};
    std::atomic<bool> at_blank_{false};
};

inline DisplayPhase& TitleDisplayPhase() {
    static DisplayPhase phase;
    return phase;
}

}  // namespace temp_recomp
