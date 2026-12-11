// Adapted from the project's XboxXBERecomp Win32 entry point. See vendor/licenses/XboxXBERecomp/LICENSE.
#include "windows_game_host.h"

#include <timeapi.h>

namespace temp_recomp {

int RunWindowsGameHost(HINSTANCE instance, const WindowsGameHost& host, void* context) {
    struct TimerPeriod {
        bool active = timeBeginPeriod(1) == TIMERR_NOERROR;
        ~TimerPeriod() {
            if (active) timeEndPeriod(1);
        }
    } timer;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    if (!host.prepare(context)) return 1;

    WNDCLASSEXW window_class{sizeof(window_class)};
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = host.window_proc;
    window_class.hInstance = instance;
    window_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(host.icon_resource));
    window_class.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    window_class.lpszClassName = host.class_name;
    const ATOM registered_class = RegisterClassExW(&window_class);
    if (!registered_class) {
        host.report_error(context, "RegisterClassExW", GetLastError());
        return 1;
    }

    HWND window = CreateWindowExW(0, MAKEINTATOM(registered_class), host.title, WS_POPUP,
                                  0, 0, 1280, 720, nullptr, nullptr, instance, nullptr);
    if (!window) {
        const DWORD error = GetLastError();
        UnregisterClassW(MAKEINTATOM(registered_class), instance);
        host.report_error(context, "CreateWindowExW", error);
        return 1;
    }

    int exit_code = 1;
    if (host.start_game(context, window)) {
        MSG message;
        int status;
        while ((status = GetMessageW(&message, nullptr, 0, 0)) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (status == -1) host.report_error(context, "GetMessageW", GetLastError());
        exit_code = status == 0 ? 0 : 1;
        host.shutdown(context, exit_code);
    }
    DestroyWindow(window);
    UnregisterClassW(MAKEINTATOM(registered_class), instance);
    return exit_code;
}

}  // namespace temp_recomp
