// The Xbox quick-reboot adapter persists one guest launch-data page.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <utility>

namespace temp_recomp {

inline constexpr uint32_t LaunchPageBytes = 0x1000;

enum class LaunchPageLoadStatus { Loaded, Incomplete, ReadFailed, OutOfMemory };

struct LaunchPageLoad {
    uint32_t address;
    LaunchPageLoadStatus status;
};

template<class Allocate, class Store, class Release>
LaunchPageLoad InstallLaunchPage(std::span<const uint8_t, LaunchPageBytes> page,
                                 Allocate&& allocate, Store&& store, Release&& release) {
    const uint32_t address = allocate(LaunchPageBytes);
    if (!address) return {0, LaunchPageLoadStatus::OutOfMemory};
    try {
        store(address, std::span<const uint8_t>(page));
    } catch (...) {
        release(address);
        throw;
    }
    return {address, LaunchPageLoadStatus::Loaded};
}

// Publish only after a complete read. The adapter supplies tracked guest memory.
template<class Allocate, class Store, class Release>
LaunchPageLoad LoadPersistedLaunchPage(std::FILE* input, Allocate&& allocate,
                                       Store&& store, Release&& release) {
    std::array<uint8_t, LaunchPageBytes> page;
    if (std::fread(page.data(), 1, page.size(), input) != page.size()) {
        const bool truncated = std::feof(input) && !std::ferror(input);
        return {0, truncated ? LaunchPageLoadStatus::Incomplete : LaunchPageLoadStatus::ReadFailed};
    }
    return InstallLaunchPage(page, std::forward<Allocate>(allocate),
                             std::forward<Store>(store), std::forward<Release>(release));
}

} // namespace temp_recomp
