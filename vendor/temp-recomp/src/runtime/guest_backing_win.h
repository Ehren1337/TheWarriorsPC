// Adapted from XboxXBERecomp runtime/kernel/memory.cpp.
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

namespace detail {

struct GuestPlaceholderFunctions {
    using Alloc = PVOID (WINAPI*)(HANDLE, PVOID, SIZE_T, ULONG, ULONG, MEM_EXTENDED_PARAMETER*, ULONG);
    using Map = PVOID (WINAPI*)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG,
                              MEM_EXTENDED_PARAMETER*, ULONG);
    Alloc reserve = nullptr;
    Map map = nullptr;
};

inline GuestPlaceholderFunctions LoadGuestPlaceholderFunctions() noexcept {
    const auto module = GetModuleHandleW(L"KernelBase.dll");
    if (!module) return {};
    return {
        reinterpret_cast<GuestPlaceholderFunctions::Alloc>(GetProcAddress(module, "VirtualAlloc2")),
        reinterpret_cast<GuestPlaceholderFunctions::Map>(GetProcAddress(module, "MapViewOfFile3"))
    };
}

inline uint8_t* TryMapGuestPlaceholders(const GuestPlaceholderFunctions& functions, HANDLE section,
                                       const std::array<size_t, 6>& cuts, uint64_t hint) noexcept {
    const auto process = GetCurrentProcess();
    auto* base = static_cast<uint8_t*>(functions.reserve(process, reinterpret_cast<void*>(hint),
        cuts.back(), MEM_RESERVE | MEM_RESERVE_PLACEHOLDER, PAGE_NOACCESS, nullptr, 0));
    if (!base) return nullptr;

    // Each split leaves the two new ranges reserved. All five pieces remain
    // owned while the two physical aliases and the three private ranges replace them.
    const size_t last = cuts.size() - 2;
    size_t split = 0;
    for (; split < last; ++split) {
        if (!VirtualFree(base + cuts[split], cuts[split + 1] - cuts[split],
                         MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER))
            break;
    }
    size_t replaced = 0;
    if (split == last) {
        for (; replaced <= last; ++replaced) {
            auto* address = base + cuts[replaced];
            const auto bytes = cuts[replaced + 1] - cuts[replaced];
            const auto installed = replaced % 2
                ? functions.map(section, process, address, 0, bytes, MEM_REPLACE_PLACEHOLDER,
                                PAGE_READWRITE, nullptr, 0)
                : functions.reserve(process, address, bytes, MEM_RESERVE | MEM_REPLACE_PLACEHOLDER,
                                    PAGE_NOACCESS, nullptr, 0);
            if (!installed) break;
        }
        if (replaced > last) return base;
    }

    // A failed split leaves a single remainder. An installed shared view
    // must be unmapped, while private reservations and placeholders use VirtualFree.
    for (size_t index = 0; index <= split; ++index) {
        auto* address = base + cuts[index];
        if (index < replaced && index % 2)
            UnmapViewOfFile(address);
        else
            VirtualFree(address, 0, MEM_RELEASE);
    }
    return nullptr;
}

} // namespace detail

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
    const auto placeholders = detail::LoadGuestPlaceholderFunctions();
    if (placeholders.reserve && placeholders.map) {
        for (const auto hint : hints) {
            result = detail::TryMapGuestPlaceholders(placeholders, section, cuts, hint);
            if (result) {
                CloseHandle(section);
                return result;
            }
        }
    }

    // Older Windows builds, or a host that refuses placeholder operations,
    // can use the original attempt with its complete rollback.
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
