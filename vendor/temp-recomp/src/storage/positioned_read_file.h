#pragma once

// Native file access adapted from XboxXBERecomp runtime/kernel/disc.cpp
// (MIT, Copyright (c) 2026 TGP482). The full notice is in
// vendor/licenses/XboxXBERecomp/LICENSE, which accompanies this component.
#include <cstdint>
#include <filesystem>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace temp_recomp::storage {

inline constexpr intptr_t kInvalidPositionedFile = -1;

inline intptr_t OpenPositionedReadFile(const std::filesystem::path& path) {
#ifdef _WIN32
    return reinterpret_cast<intptr_t>(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                                  nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr));
#else
    return open(path.c_str(), O_RDONLY);
#endif
}

inline void ClosePositionedReadFile(intptr_t file) {
    if (file == kInvalidPositionedFile) return;
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(file));
#else
    close(static_cast<int>(file));
#endif
}

// Positional reads on one immutable file may run concurrently. This call
// returns after the write to destination completes, including pending I/O.
inline uint32_t ReadPositionedFile(intptr_t file, uint64_t at, void* destination, uint32_t length) {
    if (!length || file == kInvalidPositionedFile) return 0;
#ifdef _WIN32
    struct ReadEvent {
        HANDLE handle = nullptr;
        ~ReadEvent() { if (handle) CloseHandle(handle); }
    };
    thread_local ReadEvent event;
    if (!event.handle) {
        event.handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event.handle) return 0;
    }
    OVERLAPPED operation{};
    operation.Offset = static_cast<DWORD>(at);
    operation.OffsetHigh = static_cast<DWORD>(at >> 32);
    operation.hEvent = event.handle;
    const auto handle = reinterpret_cast<HANDLE>(file);
    if (!ReadFile(handle, destination, length, nullptr, &operation) && GetLastError() != ERROR_IO_PENDING)
        return 0;
    DWORD bytes = 0;
    return GetOverlappedResult(handle, &operation, &bytes, TRUE) ? bytes : 0;
#else
    const auto bytes = pread(static_cast<int>(file), destination, length, static_cast<off_t>(at));
    return bytes > 0 ? static_cast<uint32_t>(bytes) : 0;
#endif
}

} // namespace temp_recomp::storage
