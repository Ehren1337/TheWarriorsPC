// Adapted from the project's XboxXBERecomp Win32 entry point. See vendor/licenses/XboxXBERecomp/LICENSE.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace temp_recomp {

struct WindowsGameHost {
    const wchar_t* class_name;
    const wchar_t* title;
    int icon_resource;
    WNDPROC window_proc;
    bool (*prepare)(void* context);
    bool (*start_game)(void* context, HWND window);
    void (*report_error)(void* context, const char* operation, DWORD error);
    void (*shutdown)(void* context, int exit_code);
};

// Runs on the window thread. The shutdown callback can drain rendering while
// the HWND is still valid. A failed prepare or start never enters the message loop.
int RunWindowsGameHost(HINSTANCE instance, const WindowsGameHost& host, void* context);

}  // namespace temp_recomp
