#pragma once

#include <cstdint>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace temp_recomp {

// Fixed guest ABI record widths shared by all file backing types.
constexpr uint32_t FileQueryInformationBytes(uint32_t information_class) noexcept {
    switch (information_class) {
        case 4: return 0x28; // FileBasicInformation
        case 5: return 0x18; // FileStandardInformation
        case 14: return 8;   // FilePositionInformation
        case 16: return 4;   // FileModeInformation
        case 22: return 4;   // FileAlignmentInformation
        case 34: return 0x38; // FileNetworkOpenInformation
        default: return 0;
    }
}

#ifdef _WIN32
// The guest adapter serializes the open file and publishes only on success.
inline bool QueryOpenFileInformation(HANDLE handle, uint32_t information_class,
                                     FILE_BASIC_INFO& basic, FILE_STANDARD_INFO& standard) noexcept {
    if (information_class != 5 &&
        !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic)))
        return false;
    return information_class == 4 ||
        GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof(standard));
}

inline DWORD QueryPathFileInformation(const wchar_t* path, FILE_BASIC_INFO& basic,
                                      FILE_STANDARD_INFO& standard) noexcept {
    const HANDLE handle = CreateFileW(path, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError();
    const DWORD error = QueryOpenFileInformation(handle, 34, basic, standard)
        ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    return error;
}
#endif

} // namespace temp_recomp
