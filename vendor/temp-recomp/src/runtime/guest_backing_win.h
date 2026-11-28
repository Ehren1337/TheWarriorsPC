// Adapted from vendor/xbox-xbe-recomp/runtime/kernel/memory.cpp.
// SPDX-License-Identifier: MIT
//
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <windows.h>

namespace temp_recomp {

// The caller supplies two ordered, allocation-aligned aliases in a flat guest
// range, separated and surrounded by private space. On success the mappings
// live for the process lifetime. Both views share one physical backing.
inline uint8_t* MapGuestBackingWindows(size_t address_space_bytes, uint32_t first_alias,
                                      uint32_t second_alias, uint32_t physical_bytes) noexcept {
    if (!first_alias || !physical_bytes || uint64_t(first_alias) + physical_bytes >= second_alias ||
        uint64_t(second_alias) + physical_bytes >= address_space_bytes)
        return nullptr;
    const std::array<size_t, 6> cuts{
        0, first_alias, size_t(first_alias) + physical_bytes,
        second_alias, size_t(second_alias) + physical_bytes, address_space_bytes
    };
    constexpr std::array<uint64_t, 4> hints{0x100000000ull, 0x200000000ull, 0x300000000ull, 0};
    const HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                               0, physical_bytes, nullptr);
    if (!section) return nullptr;

    uint8_t* result = nullptr;
    for (const auto hint : hints) {
        const auto probe = VirtualAlloc(reinterpret_cast<void*>(hint), address_space_bytes,
                                        MEM_RESERVE, PAGE_NOACCESS);
        if (!probe) continue;
        const auto base = reinterpret_cast<uintptr_t>(probe);
        if (!VirtualFree(probe, 0, MEM_RELEASE)) break;

        // Allocations may win a race after the probe is released. Remember
        // only the reservations and views this attempt actually acquired.
        std::array<void*, 3> reservations{};
        size_t ready = 0;
        for (; ready < reservations.size(); ++ready) {
            const auto index = ready * 2;
            const auto expected = reinterpret_cast<void*>(base + cuts[index]);
            reservations[ready] = VirtualAlloc(expected, cuts[index + 1] - cuts[index],
                                                MEM_RESERVE, PAGE_NOACCESS);
            if (reservations[ready] != expected) break;
        }

        std::array<void*, 2> views{};
        if (ready == reservations.size()) {
            const auto first = reinterpret_cast<void*>(base + first_alias);
            const auto second = reinterpret_cast<void*>(base + second_alias);
            views[0] = MapViewOfFileEx(section, FILE_MAP_ALL_ACCESS, 0, 0, physical_bytes, first);
            if (views[0] == first)
                views[1] = MapViewOfFileEx(section, FILE_MAP_ALL_ACCESS, 0, 0, physical_bytes, second);
            if (views[1] == second) {
                result = reinterpret_cast<uint8_t*>(base);
                break;
            }
        }
        for (auto view : views) {
            if (view) UnmapViewOfFile(view);
        }
        for (auto reservation : reservations) {
            if (reservation) VirtualFree(reservation, 0, MEM_RELEASE);
        }
    }
    // Each mapped view holds a reference to the section after this close.
    CloseHandle(section);
    return result;
}

} // namespace temp_recomp
