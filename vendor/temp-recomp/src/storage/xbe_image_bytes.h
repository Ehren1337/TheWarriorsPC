#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace temp_recomp {

// One owner from the initial file read through image publication. Large
// Windows inputs can release the packed region without copying the prefix.
class XbeImageBytes {
public:
    XbeImageBytes() = default;
    explicit XbeImageBytes(std::vector<uint8_t> bytes) noexcept : heap_(std::move(bytes)) {}
    XbeImageBytes(XbeImageBytes&&) noexcept = default;
    XbeImageBytes& operator=(XbeImageBytes&&) noexcept = default;

    static XbeImageBytes Allocate(size_t size) {
        XbeImageBytes bytes;
#ifdef _WIN32
        constexpr size_t minimum_pack_size = 2 * 1024 * 1024;
        if (size >= minimum_pack_size) {
            SYSTEM_INFO system{};
            GetSystemInfo(&system);
            const size_t page = system.dwPageSize;
            if (page && size <= (std::numeric_limits<size_t>::max)() - (page - 1)) {
                const size_t commit = (size + page - 1) / page * page;
                auto* address = static_cast<uint8_t*>(
                    VirtualAlloc(nullptr, commit, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
                if (address) {
                    bytes.reserved_.reset(address);
                    bytes.size_ = size;
                    bytes.committed_ = commit;
                    bytes.page_size_ = page;
                    return bytes;
                }
            }
        }
#endif
        bytes.heap_.resize(size);
        return bytes;
    }

    bool CanReuseForPacking() const noexcept {
#ifdef _WIN32
        return bool(reserved_);
#else
        return false;
#endif
    }

    size_t size() const noexcept {
#ifdef _WIN32
        if (reserved_) return size_;
#endif
        return heap_.size();
    }

    size_t capacity() const noexcept {
#ifdef _WIN32
        if (reserved_) return committed_;
#endif
        return heap_.capacity();
    }

    uint8_t* data() noexcept {
#ifdef _WIN32
        if (reserved_) return reserved_.get();
#endif
        return heap_.data();
    }

    const uint8_t* data() const noexcept {
#ifdef _WIN32
        if (reserved_) return reserved_.get();
#endif
        return heap_.data();
    }

    auto View() const noexcept { return std::span<const uint8_t>(data(), size()); }
    auto begin() const noexcept { return View().begin(); }
    auto end() const noexcept { return View().end(); }

    // Gives the existing vector-backed parser the original storage for
    // inputs that did not reserve an allocation.
    std::vector<uint8_t> TakeHeap() && noexcept { return std::move(heap_); }

private:
    friend class RetainedImage;

    // Call only after CanReuseForPacking and with checked bounds. If the
    // platform cannot decommit, the compacted bytes still have their owner
    // and capacity() continues to report the actual commitment.
    void RemovePackedRange(size_t first, size_t end) noexcept {
#ifdef _WIN32
        std::memmove(data() + first, data() + end, size_ - end);
        size_ -= end - first;
        const size_t kept = (size_ + page_size_ - 1) / page_size_ * page_size_;
        if (kept < committed_ && VirtualFree(data() + kept, committed_ - kept, MEM_DECOMMIT))
            committed_ = kept;
#else
        (void)first;
        (void)end;
#endif
    }

    std::vector<uint8_t> heap_;
#ifdef _WIN32
    struct ReleaseReservation {
        void operator()(uint8_t* address) const noexcept { VirtualFree(address, 0, MEM_RELEASE); }
    };
    std::unique_ptr<uint8_t, ReleaseReservation> reserved_;
    size_t size_ = 0;
    size_t committed_ = 0;
    size_t page_size_ = 0;
#endif
};

} // namespace temp_recomp

