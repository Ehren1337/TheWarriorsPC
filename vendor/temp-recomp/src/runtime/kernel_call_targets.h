// Call target registration carried forward from the modified XboxXBERecomp
// runtime/cpu/dispatch.cpp.
/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace temp_recomp {

inline constexpr uint32_t kKernelExportCount = 400;
inline constexpr uint32_t kKernelThunkBase = 0xFE000000;
inline constexpr uint32_t kHostThunkBase = 0xFD000000;
inline constexpr uint32_t kGuestThunkStride = 4;

constexpr uint32_t KernelThunkAddress(uint32_t ordinal) noexcept {
    return kKernelThunkBase + ordinal * kGuestThunkStride;
}

// Preserve the original byte-to-slot mapping for addresses within a thunk.
constexpr uint32_t KernelThunkOrdinal(uint32_t address) noexcept {
    const uint32_t slot = (address - kKernelThunkBase) / kGuestThunkStride;
    return slot < kKernelExportCount ? slot : kKernelExportCount;
}

// Register exports before starting guest execution. Guest threads then read
// immutable bindings. The host supplies the guest memory range for data exports.
template<class Function>
class KernelExportTable {
public:
    constexpr KernelExportTable(uint32_t data_begin, uint32_t data_end) noexcept
        : data_next_(data_begin), data_end_(data_end) {}

    bool RegisterFunction(uint32_t ordinal, const char* name, Function function) noexcept {
        if (ordinal >= kKernelExportCount) return false;
        names_[ordinal] = name;
        functions_[ordinal] = function;
        return true;
    }

    uint32_t RegisterData(uint32_t ordinal, const char* name, uint32_t size) {
        if (ordinal >= kKernelExportCount) return 0;
        std::lock_guard lock(data_lock_);
        if (data_[ordinal]) return data_[ordinal];

        constexpr uint64_t alignment_mask = 15;
        const uint64_t address = (uint64_t(data_next_) + alignment_mask) & ~alignment_mask;
        const uint64_t extent = (uint64_t(size) + alignment_mask) & ~alignment_mask;
        if (!address || !extent || address + extent > data_end_) return 0;

        data_next_ = static_cast<uint32_t>(address + extent);
        names_[ordinal] = name;
        data_[ordinal] = static_cast<uint32_t>(address);
        return data_[ordinal];
    }

    Function FindFunction(uint32_t ordinal) const noexcept {
        return ordinal < kKernelExportCount ? functions_[ordinal] : Function{};
    }

    uint32_t DataAddress(uint32_t ordinal) const noexcept {
        return ordinal < kKernelExportCount ? data_[ordinal] : 0;
    }

    const char* RegisteredName(uint32_t ordinal) const noexcept {
        return ordinal < kKernelExportCount ? names_[ordinal] : nullptr;
    }

    bool Matches(uint32_t ordinal, Function function) const noexcept {
        return ordinal < kKernelExportCount && functions_[ordinal] == function;
    }

    bool HasExport(uint32_t ordinal) const noexcept {
        return ordinal < kKernelExportCount && (functions_[ordinal] || data_[ordinal]);
    }

private:
    // Keep the hot function lookup separate from names and 32-bit addresses.
    std::array<Function, kKernelExportCount> functions_{};
    std::array<const char*, kKernelExportCount> names_{};
    std::array<uint32_t, kKernelExportCount> data_{};
    uint32_t data_next_;
    uint32_t data_end_;
    std::mutex data_lock_;
};

template<class Function>
class HostThunkTable {
public:
    uint32_t Register(Function function) {
        std::lock_guard lock(lock_);
        const auto found = std::find(functions_.begin(), functions_.end(), function);
        if (found != functions_.end()) {
            return kHostThunkBase + static_cast<uint32_t>(found - functions_.begin()) * kGuestThunkStride;
        }
        if (functions_.size() >= (kKernelThunkBase - kHostThunkBase) / kGuestThunkStride)
            throw std::overflow_error("Xbox host thunk address range exhausted");
        const auto slot = static_cast<uint32_t>(functions_.size());
        functions_.push_back(function);
        return kHostThunkBase + slot * kGuestThunkStride;
    }

    Function Find(uint32_t address) {
        if (address < kHostThunkBase || address >= kKernelThunkBase) return Function{};
        const uint32_t slot = (address - kHostThunkBase) / kGuestThunkStride;
        std::lock_guard lock(lock_);
        return slot < functions_.size() ? functions_[slot] : Function{};
    }

private:
    std::vector<Function> functions_;
    std::mutex lock_;
};

} // namespace temp_recomp
