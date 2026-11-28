#pragma once

#include <cassert>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace temp_recomp {

// The voice lock serializes access. Growth adds two slots and keeps every
// live packet in place. Retired slots release their packet leases immediately.
template<class Packet>
class AudioPacketQueue {
    static_assert(std::is_nothrow_default_constructible_v<Packet>);
    static_assert(std::is_nothrow_move_assignable_v<Packet>);

    static constexpr std::size_t slots_per_block = 2;
    struct Block {
        Block* previous = nullptr;
        Block* next = nullptr;
        Packet packets[slots_per_block];
    };

public:
    AudioPacketQueue() = default;
    AudioPacketQueue(AudioPacketQueue&& other) noexcept { *this = std::move(other); }
    ~AudioPacketQueue() { clear(); }

    AudioPacketQueue& operator=(AudioPacketQueue&& other) noexcept {
        if (this != &other) {
            clear();
            first_ = std::exchange(other.first_, nullptr);
            last_ = std::exchange(other.last_, nullptr);
            size_ = std::exchange(other.size_, 0);
            first_offset_ = std::exchange(other.first_offset_, 0);
        }
        return *this;
    }

    bool empty() const noexcept { return size_ == 0; }
    std::size_t size() const noexcept { return size_; }

    Packet& front() noexcept {
        assert(!empty());
        return first_->packets[first_offset_];
    }

    Packet& back() noexcept {
        assert(!empty());
        return last_->packets[(first_offset_ + size_ - 1) % slots_per_block];
    }

    // The mixer reads index 1 to interpolate across a packet boundary. Use
    // ForEach when visiting the entire queue to traverse each block once.
    Packet& operator[](std::size_t offset) noexcept {
        assert(offset < size_);
        auto* block = first_;
        offset += first_offset_;
        while (offset >= slots_per_block) {
            block = block->next;
            offset -= slots_per_block;
        }
        return block->packets[offset];
    }

    template<class Visit>
    void ForEach(Visit&& visit) {
        auto* block = first_;
        auto offset = first_offset_;
        for (auto remaining = size_; remaining != 0; --remaining) {
            visit(block->packets[offset]);
            if (++offset == slots_per_block) {
                offset = 0;
                block = block->next;
            }
        }
    }

    void push_back(Packet&& packet) {
        const auto offset = (first_offset_ + size_) % slots_per_block;
        if (!last_) {
            first_ = last_ = new Block;
        } else if (!offset && size_) {
            if (!last_->next) {
                last_->next = new Block;
                last_->next->previous = last_;
            }
            last_ = last_->next;
        }
        last_->packets[offset] = std::move(packet);
        ++size_;
    }

    void pop_front() noexcept {
        front() = Packet{};
        --size_;
        if (empty()) {
            ResetEmpty();
        } else if (++first_offset_ == slots_per_block) {
            auto* retired = first_;
            first_ = retired->next;
            first_->previous = nullptr;
            first_offset_ = 0;
            if (last_->next) {
                delete retired;
            } else {
                retired->previous = last_;
                retired->next = nullptr;
                last_->next = retired;
            }
        }
    }

    void pop_back() noexcept {
        back() = Packet{};
        --size_;
        if (empty()) {
            ResetEmpty();
        } else if ((first_offset_ + size_) % slots_per_block == 0) {
            delete std::exchange(last_->next, nullptr);
            last_ = last_->previous;
        }
    }

    void clear() noexcept {
        while (first_) {
            auto* next = first_->next;
            delete first_;
            first_ = next;
        }
        last_ = nullptr;
        first_offset_ = size_ = 0;
    }

private:
    void ResetEmpty() noexcept {
        first_offset_ = 0;
        delete std::exchange(last_->next, nullptr);
    }

    // The blocks from first to last are live. A single empty block may follow
    // last for reuse at the next boundary. Flush frees the entire chain.
    Block* first_ = nullptr;
    Block* last_ = nullptr;
    std::size_t size_ = 0;
    std::size_t first_offset_ = 0;
};

}  // namespace temp_recomp
