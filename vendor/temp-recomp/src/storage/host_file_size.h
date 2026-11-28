#pragma once

#include <cstdint>
#include <cstdio>
#include <limits>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace temp_recomp::storage {

enum class FileSizeKind { EndOfFile, Allocation };

#ifdef _WIN32
inline HANDLE HostFileHandle(std::FILE* stream) {
    return reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream)));
}
#endif

// The caller owns the stream, has flushed its buffering, and serializes I/O.
inline std::error_code ResizeOpenFile(std::FILE* stream, int64_t length, FileSizeKind kind) {
#ifdef _WIN32
    const auto handle = HostFileHandle(stream);
    if (kind == FileSizeKind::Allocation) {
        FILE_STANDARD_INFO current{};
        if (!GetFileInformationByHandleEx(handle, FileStandardInfo, &current, sizeof(current)))
            return {static_cast<int>(GetLastError()), std::system_category()};
        if (length >= current.EndOfFile.QuadPart) {
            FILE_ALLOCATION_INFO info{};
            info.AllocationSize.QuadPart = length;
            if (!SetFileInformationByHandle(handle, FileAllocationInfo, &info, sizeof(info)))
                return {static_cast<int>(GetLastError()), std::system_category()};
            return {};
        }
        // Keep the guest's byte-exact truncation when the native allocation
        // operation would round a request below EOF up to a cluster boundary.
    }
    FILE_END_OF_FILE_INFO info{};
    info.EndOfFile.QuadPart = length;
    if (!SetFileInformationByHandle(handle, FileEndOfFileInfo, &info, sizeof(info)))
        return {static_cast<int>(GetLastError()), std::system_category()};
#else
    if (length > std::numeric_limits<off_t>::max())
        return std::make_error_code(std::errc::value_too_large);
    const int fd = fileno(stream);
    if (kind == FileSizeKind::Allocation) {
        struct stat info{};
        if (fstat(fd, &info) != 0) return {errno, std::generic_category()};
        // POSIX cannot set an exact reservation independently of EOF.
        if (length >= info.st_size)
            return std::make_error_code(std::errc::operation_not_supported);
    }
    if (ftruncate(fd, static_cast<off_t>(length)) != 0) {
        const int error = errno;
        if (error == EINVAL) {
            const int flags = fcntl(fd, F_GETFL);
            if (flags != -1 && (flags & O_ACCMODE) == O_RDONLY)
                return std::make_error_code(std::errc::permission_denied);
        }
        return {error, std::generic_category()};
    }
#endif
    return {};
}

} // namespace temp_recomp::storage
