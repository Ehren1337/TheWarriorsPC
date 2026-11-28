#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <memory>
#include <utility>

namespace temp_recomp {

// Guest-visible page state for one reservation. The memory manager serializes
// access and performs backing operations before publishing state here.
class ReservationPages {
public:
    struct Run {
        uint32_t pages;
        bool committed;
    };

    explicit ReservationPages(uint32_t pages = 0, bool committed = false)
        : first_word_(committed ? ~uint64_t{0} : 0),
          pages_(pages), committed_(committed ? pages : 0) {
        if (pages > kWordBits) {
            const uint32_t count = (pages - 1) / kWordBits;
            extra_words_ = std::make_unique_for_overwrite<uint64_t[]>(count);
            std::fill_n(extra_words_.get(), count, first_word_);
        }
    }

    ReservationPages(ReservationPages&& other) noexcept { *this = std::move(other); }
    ReservationPages& operator=(ReservationPages&& other) noexcept {
        if (this != &other) {
            first_word_ = std::exchange(other.first_word_, 0);
            extra_words_ = std::move(other.extra_words_);
            pages_ = std::exchange(other.pages_, 0);
            committed_ = std::exchange(other.committed_, 0);
        }
        return *this;
    }

    bool Set(uint32_t first, uint32_t count, bool committed) noexcept {
        if (first > pages_ || count > pages_ - first) return false;
        while (count) {
            const uint32_t offset = first % kWordBits;
            const uint32_t width = std::min(count, kWordBits - offset);
            const uint64_t mask = (~uint64_t{0} >> (kWordBits - width)) << offset;
            uint64_t& word = Word(first / kWordBits);
            committed_ -= std::popcount(word & mask);
            if (committed) {
                word |= mask;
                committed_ += width;
            } else {
                word &= ~mask;
            }
            first += width;
            count -= width;
        }
        return true;
    }

    Run RunFrom(uint32_t first) const noexcept {
        if (first >= pages_) return {0, false};
        uint32_t cursor = first;
        uint64_t word = Word(cursor / kWordBits);
        const bool committed = (word >> (cursor % kWordBits)) & 1;
        for (;;) {
            const uint32_t offset = cursor % kWordBits;
            const uint32_t remaining = pages_ - cursor;
            const uint64_t different = (committed ? ~word : word) >> offset;
            if (different) {
                const auto same = static_cast<uint32_t>(std::countr_zero(different));
                return {cursor - first + std::min(remaining, same), committed};
            }
            const uint32_t width = kWordBits - offset;
            if (remaining <= width || committed_ == (committed ? pages_ : 0))
                return {pages_ - first, committed};
            cursor += width;
            word = Word(cursor / kWordBits);
        }
    }

    uint32_t Committed() const noexcept { return committed_; }

private:
    static constexpr uint32_t kWordBits = 64;

    uint64_t& Word(uint32_t index) noexcept { return index ? extra_words_[index - 1] : first_word_; }
    uint64_t Word(uint32_t index) const noexcept { return index ? extra_words_[index - 1] : first_word_; }

    uint64_t first_word_;
    std::unique_ptr<uint64_t[]> extra_words_;
    uint32_t pages_;
    uint32_t committed_;
};

} // namespace temp_recomp
