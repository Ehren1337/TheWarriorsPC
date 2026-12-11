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
// Moved from the project's bundled runtime/app/main.cpp.
// the host: window, message loop, crash dumps; the game is described by app::kGame
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <thread>
#include <vector>

#include <imgui.h>
#include <backends/imgui_impl_win32.h>

#include "app.h"
#include "benchmark_frame_cap.h"
#include "crash_guest_memory.h"
#include "../audio/output.h"
#include "../core/diag.h"
#include "../core/log.h"
#include "../frame_pause.h"
#include "../guest_cpu.h"
#include "../guest_dispatch.h"
#include "../guest_kernel_memory.h"
#include "../display_phase.h"
#include "../host_frame_pacer.h"
#include "../kernel_lifecycle.h"
#include "../kernel_thread.h"
#include "../pause_menu.h"
#include "../shutdown_state.h"
#include "../windows_game_host.h"
#include "../windows_relaunch.h"
#include "../../input/sdl_gamepad.h"
#include "../../render/native_graphics_backend.h"
#include "../../storage/dev_movie.h"
#include "../../storage/disc.h"
#include "image_symbols.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
extern const char kImageDiscPath[];  // where the XBE is on the disc, written by CMake

namespace app {

namespace {

HWND g_hwnd = nullptr;
constexpr UINT kApplyDisplay = WM_APP + 1, kOpenWindow = WM_APP + 2, kPausePress = WM_APP + 3;
std::optional<uint32_t> g_benchmark_fps_cap;
bool g_mode_changed = false;
bool g_apply_posted = false;  // a display apply is waiting in the queue or running
// The window of the instance this one replaced (a quick reboot or a restart), until this one opens:
// it opens on that monitor and, windowed, at that place, maximized if that one was.
std::optional<temp_recomp::HandedWindow> g_handed;

// Keep only the newest existing dump, so a new one leaves at most two. Dumps are
// tens of MiB each and are never needed in bulk; unbounded growth wastes disk
// space and SSD writes. Only regular *.dmp files directly inside the folder are
// removed: subfolders and links are never followed, and a linked folder is
// left alone entirely. Uses no heap allocation, since it runs inside a crash.
void PruneCrashDumps(const std::filesystem::path& dir) {
    const DWORD folder = GetFileAttributesW(dir.c_str());
    if (folder == INVALID_FILE_ATTRIBUTES || !(folder & FILE_ATTRIBUTE_DIRECTORY) ||
        (folder & FILE_ATTRIBUTE_REPARSE_POINT))
        return;
    wchar_t pattern[MAX_PATH], newest[MAX_PATH] = {}, victim[MAX_PATH];
    if (swprintf(pattern, MAX_PATH, L"%ls\\*.dmp", dir.c_str()) < 0) return;
    const auto removable = [](const WIN32_FIND_DATAW& f) {
        return !(f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    };
    WIN32_FIND_DATAW f;
    FILETIME newest_time{};
    HANDLE find = FindFirstFileW(pattern, &f);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (removable(f) && CompareFileTime(&f.ftLastWriteTime, &newest_time) >= 0) {
            newest_time = f.ftLastWriteTime;
            wcsncpy_s(newest, f.cFileName, _TRUNCATE);
        }
    } while (FindNextFileW(find, &f));
    FindClose(find);
    find = FindFirstFileW(pattern, &f);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (removable(f) && _wcsicmp(f.cFileName, newest) != 0 &&
            swprintf(victim, MAX_PATH, L"%ls\\%ls", dir.c_str(), f.cFileName) > 0)
            DeleteFileW(victim);
    } while (FindNextFileW(find, &f));
    FindClose(find);
}

// The message of a C++ exception nobody caught, from the type records the compiler attached to it
const char* UncaughtMessage(const EXCEPTION_RECORD& record) {
    constexpr DWORD cpp_exception = 0xE06D7363;
    if (record.ExceptionCode != cpp_exception || record.NumberParameters < 4 || !record.ExceptionInformation[1] ||
        !record.ExceptionInformation[2]) return nullptr;
    const auto base = record.ExceptionInformation[3];
    const auto at = [base](int32_t offset) { return reinterpret_cast<const int32_t*>(base + uint32_t(offset)); };
    const int32_t* thrown = reinterpret_cast<const int32_t*>(record.ExceptionInformation[2]);
    const int32_t* types = at(thrown[3]);
    for (int32_t i = 0; i < types[0]; ++i) {
        const int32_t* type = at(types[1 + i]);
        const char* name = reinterpret_cast<const char*>(at(type[1])) + 2 * sizeof(void*);
        if (!std::strcmp(name, ".?AVexception@std@@"))
            return reinterpret_cast<const std::exception*>(record.ExceptionInformation[1] + type[2])->what();
    }
    return nullptr;
}

// crash dump in CrashDumps beside the exe
LONG WINAPI WriteCrashDump(EXCEPTION_POINTERS* e) {
    // Ordinary dump behavior is unchanged.Optional bounded guest pages add
    // object/table evidence;the callback does not capture the whole guest heap.
    GuestCrashMemory guest_pages;
    const bool guest_memory=GuestCrashMemoryRequested();
    if(guest_memory)if(auto*t=kernel::Current();t&&t->ctx){
        const auto&ctx=*t->ctx;
        const uint32_t roots[]={ctx.eax,ctx.ecx,ctx.edx,ctx.ebx,ctx.esp,ctx.ebp,ctx.esi,ctx.edi,ctx.fs_base};
        guest_pages.Collect(kernel::g_base,uint64_t(1)<<32,roots);
    }
    if (kernel::Thread* t = kernel::Current(); e && t && t->ctx) {
        auto* r = e->ExceptionRecord;
        LOGE("exception %08lX at %p on guest thread %X", r->ExceptionCode, r->ExceptionAddress, t->id);
        if (const char* message = UncaughtMessage(*r)) LOGE("  %s", message);
        if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
            uint64_t va = r->ExceptionInformation[1], g = uint64_t(reinterpret_cast<uintptr_t>(kernel::g_base));
            LOGE("  %s %llX, guest %08llX", r->ExceptionInformation[0] ? "write" : "read", (unsigned long long)va,
                 (unsigned long long)(va - g));
        }
        kernel::LogGuestStack(*t->ctx, 256);
    }
    auto dir = ExeDir() / "CrashDumps";
    CreateDirectoryW(dir.c_str(), nullptr);
    PruneCrashDumps(dir);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"%ls.%04u.%02u.%02u_%02u.%02u.%02u.dmp", kGame.name, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
             t.wSecond);
    HANDLE f = CreateFileW((dir / name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        LOGE("crash: could not create dump %ls (error %lu)", name, GetLastError());
        logx::Flush();
        return EXCEPTION_CONTINUE_SEARCH;
    }
    MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), e, FALSE};
    MINIDUMP_CALLBACK_INFORMATION callback{GuestCrashMemory::Callback,&guest_pages};
    MINIDUMP_USER_STREAM stream{GuestCrashMemory::StreamType,sizeof(GuestCrashMemory::Metadata),const_cast<GuestCrashMemory::Metadata*>(&guest_pages.Info())};
    MINIDUMP_USER_STREAM_INFORMATION extra{1,&stream};
    const BOOL written=MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                      MINIDUMP_TYPE(MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithThreadInfo |
                                    MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory),
                      e ? &info : nullptr, guest_memory?&extra:nullptr, guest_memory?&callback:nullptr);
    const DWORD dump_error=written?ERROR_SUCCESS:GetLastError();
    CloseHandle(f);
    // Always record the crash in the log; quiet logging writes its file on errors.
    LOGE("crash dump %ls: written %u error %lu", name, unsigned(written), static_cast<unsigned long>(dump_error));
    if(guest_memory)LOGE("guest crash memory: requested_pages %u emitted_pages %u skipped_pages %u cap_bytes %u dump_written %u error %lu",
        guest_pages.Info().selected_count,guest_pages.Emitted(),guest_pages.Skipped(),GuestCrashMemory::MaxPages*GuestCrashMemory::PageBytes,unsigned(written),static_cast<unsigned long>(dump_error));
    logx::Flush();
    return EXCEPTION_CONTINUE_SEARCH;
}

void DumpThreads() {
    gpu::g_capture = true;
    kernel::LogGuestThreads(32);
}

// Insert: the frame capture's probe point is where the mouse points, when it is over the window's picture
void NoteCapturePointer(HWND hwnd) {
    POINT p{};
    RECT r{};
    if (GetCursorPos(&p) && ScreenToClient(hwnd, &p) && GetClientRect(hwnd, &r) && r.right > 0 && r.bottom > 0)
        diag::SetCapturePointer(float(p.x) / float(r.right), float(p.y) / float(r.bottom));
    else
        diag::SetCapturePointer(-1, -1);
}

// The title says when the game is paused and, for a few seconds, names a written capture's folder (fullscreen
// hides the title; the frozen picture and the beep still tell)
constexpr UINT_PTR kCaptureTitleTimer = 0x3f3;
// A relaunched window opens without the window animations, as if it were the old one; they come back after this.
constexpr UINT_PTR kHandedWindowTimer = 0x3f4;
// Windows animates a window that opens, closes, minimizes or maximizes. Across a relaunch both windows go without:
// the new one opens over the old one at the same place, and the old one goes away under it.
void WindowAnimations(HWND hwnd, bool on) {
    const BOOL disabled = on ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &disabled, sizeof(disabled));
}
constexpr uint32_t kNoCapture = ~0u;  // 000000 is a valid folder name
std::wstring g_plain_title;
bool g_title_paused = false;
uint32_t g_title_capture = kNoCapture;
void ShowCaptureState(HWND hwnd) {
    if (g_plain_title.empty()) {
        wchar_t title[256]{};
        GetWindowTextW(hwnd, title, int(std::size(title)));
        g_plain_title = title;
    }
    std::wstring title = g_plain_title;
    if (g_title_paused) title += L" - PAUSED";
    if (g_title_capture != kNoCapture) {
        wchar_t name[16];
        std::swprintf(name, std::size(name), L"%06u", g_title_capture);
        title += L" - frame saved: ";
        title += name;
    }
    SetWindowTextW(hwnd, title.c_str());
    if (!g_title_paused && g_title_capture == kNoCapture) g_plain_title.clear();
}
// A written capture: a short beep, and its folder in the title for five seconds
void NoteCaptureSaved(HWND hwnd, uint32_t stamp) {
    g_title_capture = stamp;
    ShowCaptureState(hwnd);
    MessageBeep(MB_OK);
    SetTimer(hwnd, kCaptureTitleTimer, 5000, nullptr);
}

// The restart buttons were held (pause_menu.h): the disc's main program starts over, as after the console's reset
// button. The title holds first, so it stops and goes quiet under the overlay's notice, and the handover to the new
// instance waits off the window thread, which keeps the old window up until the new one has presented.
std::atomic<bool> g_restarting{false};
void RestartTitle() {
    const char* exe = kernel::ImageExe("default.xbe");
    if (!exe) {
        LOGW("restart: the disc's default.xbe was not built");
        return;
    }
    if (g_restarting.exchange(true)) return;
    temp_recomp::TitlePauseMenu().Restarting();
    if (!temp_recomp::FramePause::Paused()) temp_recomp::FramePause::Toggle();
    std::thread([exe] { kernel::Restart(exe); }).detach();
}

// A key or controller button of the pause overlay, on the window thread
void HandlePause(HWND hwnd, temp_recomp::PauseAction action) {
    using Request = temp_recomp::PauseMenu::Request;
    if (diag::CaptureDir().empty() || g_restarting) return;
    if (action == temp_recomp::PauseAction::Restart) return RestartTitle();
    if (!temp_recomp::FramePause::Paused() && action != temp_recomp::PauseAction::Toggle) return;
    auto& menu = temp_recomp::TitlePauseMenu();
    switch (menu.Handle(action)) {
        case Request::Toggle:
            g_title_paused = temp_recomp::FramePause::Toggle();
            ShowCaptureState(hwnd);
            break;
        case Request::Save: {
            // the frame with its spot: the game runs until that frame is written, then holds on it
            const auto view = menu.Read();
            diag::SetCapturePointer(view.x, view.y);
            DumpThreads();
            temp_recomp::FramePause::Step();
            break;
        }
        case Request::None: break;
    }
}

// The mouse over the window's picture, as fractions of it, moves the crosshair
void PointPause(HWND hwnd, POINT p) {
    RECT r{};
    if (GetClientRect(hwnd, &r) && r.right > 0 && r.bottom > 0)
        temp_recomp::TitlePauseMenu().Point(float(p.x) / float(r.right), float(p.y) / float(r.bottom));
}

// While paused the overlay takes the keys before the game's keyboard controls do; true when it did
bool PauseInput(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    using temp_recomp::PauseAction;
    const bool picking = temp_recomp::TitlePauseMenu().Picking();
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN) {
        if (!picking) return false;
        PointPause(hwnd, {LONG(short(LOWORD(lp))), LONG(short(HIWORD(lp)))});
        if (msg == WM_LBUTTONDOWN) {
            temp_recomp::TitlePauseMenu().UseKeyboard();
            HandlePause(hwnd, PauseAction::Accept);
        }
        return true;
    }
    if (msg != WM_KEYDOWN) return false;
    if (lp & (LPARAM(1) << 30)) return true;  // a held key repeating
    temp_recomp::TitlePauseMenu().UseKeyboard();
    switch (wp) {
        case VK_UP: HandlePause(hwnd, PauseAction::Up); break;
        case VK_DOWN: HandlePause(hwnd, PauseAction::Down); break;
        case VK_LEFT: HandlePause(hwnd, PauseAction::Left); break;
        case VK_RIGHT: HandlePause(hwnd, PauseAction::Right); break;
        case VK_RETURN: HandlePause(hwnd, PauseAction::Accept); break;
        case VK_ESCAPE: HandlePause(hwnd, picking ? PauseAction::Cancel : PauseAction::Toggle); break;
        case VK_INSERT:
            HandlePause(hwnd, picking ? PauseAction::Accept : PauseAction::Pick);
            if (POINT p{}; !picking && GetCursorPos(&p) && ScreenToClient(hwnd, &p)) PointPause(hwnd, p);
            break;
    }
    return true;
}

// window thread only
void ApplyNow() {
    const Settings& s = Get();
    HMONITOR mon = MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY);
    const RECT handed = g_handed ? RECT{g_handed->left, g_handed->top, g_handed->right, g_handed->bottom} : RECT{};
    if (g_handed) mon = MonitorFromRect(&handed, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    if (g_mode_changed) {
        ChangeDisplaySettingsExW(mi.szDevice, nullptr, nullptr, 0, nullptr);
        g_mode_changed = false;
    }
    Mode out = Output();
    LONG_PTR visible = IsWindowVisible(g_hwnd) ? WS_VISIBLE : 0;  // a window held back for a splash or handover stays so
    DEVMODEW desktop{};
    desktop.dmSize = sizeof(desktop);
    EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &desktop);
    // the desktop's own size is no mode change: switching to it anyway blanks the screen for nothing
    if (s.display_mode == DisplayMode::Fullscreen && s.width && s.height &&
        (s.width != desktop.dmPelsWidth || s.height != desktop.dmPelsHeight)) {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        dm.dmPelsWidth = s.width;
        dm.dmPelsHeight = s.height;
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        g_mode_changed = ChangeDisplaySettingsExW(mi.szDevice, &dm, nullptr, CDS_FULLSCREEN, nullptr) == DISP_CHANGE_SUCCESSFUL;
        GetMonitorInfoW(mon, &mi);
    }
    if (s.display_mode == DisplayMode::Windowed && g_handed) {
        // the restored rectangle in workspace coordinates; a hidden window is maximized when it opens
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | visible);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        placement.rcNormalPosition = handed;
        placement.showCmd = !visible ? SW_HIDE : g_handed->maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        SetWindowPlacement(g_hwnd, &placement);
    } else if (s.display_mode == DisplayMode::Windowed) {
        RECT r{0, 0, LONG(out.width), LONG(out.height)};
        AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        int w = r.right - r.left, h = r.bottom - r.top;
        const RECT& a = mi.rcWork;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | visible);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, a.left + (a.right - a.left - w) / 2, a.top + (a.bottom - a.top - h) / 2, w, h,
                     SWP_FRAMECHANGED);
    } else {
        const RECT& m = mi.rcMonitor;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, WS_POPUP | visible);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_FRAMECHANGED);
    }
}

// How the game window first shows: maximized, windowed, when the instance it replaced was
int OpenCommand() {
    const bool maximized = g_handed && g_handed->maximized && Get().display_mode == DisplayMode::Windowed;
    g_handed.reset();
    return maximized ? SW_SHOWMAXIMIZED : SW_SHOW;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    {
        std::lock_guard lock(UiLock());
        if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    }
    if (temp_recomp::FramePause::Paused() && PauseInput(hwnd, msg, wp, lp)) return 0;
    if (intptr_t result = 0; kGame.message && kGame.message(hwnd, msg, wp, lp, &result)) return result;
    switch (msg) {
        case WM_KEYDOWN:
            if (lp & (LPARAM(1) << 30)) return 0;  // a held key repeating
            if (wp == VK_INSERT) {
                // save a frame at once, with the mouse's spot, and list the guest threads
                NoteCapturePointer(hwnd);
                DumpThreads();
            } else if (wp == VK_ESCAPE) {
                // capture runs: pause, to catch a glitch that would be gone before Insert
                temp_recomp::TitlePauseMenu().UseKeyboard();
                HandlePause(hwnd, temp_recomp::PauseAction::Toggle);
            }
            return 0;
        case kPausePress:
            HandlePause(hwnd, temp_recomp::PauseAction(wp));
            return 0;
        case diag::kCaptureSavedMessage:
            NoteCaptureSaved(hwnd, uint32_t(wp));
            return 0;
        case WM_TIMER:
            if (wp == kHandedWindowTimer) {
                KillTimer(hwnd, kHandedWindowTimer);
                WindowAnimations(hwnd, true);
                return 0;
            }
            if (wp != kCaptureTitleTimer) break;
            KillTimer(hwnd, kCaptureTitleTimer);
            g_title_capture = kNoCapture;
            ShowCaptureState(hwnd);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                // a changed display mode steps aside for the desktop, minimized, and comes back on return; not while
                // handing over to the next instance, which runs in the same mode
                if (g_mode_changed && !kernel::g_relaunching) {
                    MONITORINFOEXW mi{};
                    mi.cbSize = sizeof(mi);
                    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
                    ChangeDisplaySettingsExW(mi.szDevice, nullptr, nullptr, 0, nullptr);
                    g_mode_changed = false;
                    ShowWindow(hwnd, SW_MINIMIZE);
                }
            } else if (Get().display_mode == DisplayMode::Fullscreen && Get().width && Get().height && !g_mode_changed &&
                       IsWindowVisible(hwnd) && !g_apply_posted) {
                // once: restoring the window activates it again from inside the apply, and a second apply switched
                // the mode back and forth, after which presents were not taken for a while (the game stood still
                // until the next alt-tab)
                g_apply_posted = true;
                PostMessageW(hwnd, kApplyDisplay, 0, 0);
            }
            break;
        case kApplyDisplay:
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            ApplyNow();
            g_apply_posted = false;
            return 0;
        case kOpenWindow:
            CloseSplash();
            if (wp) ApplyNow();
            ShowWindow(hwnd, OpenCommand());
            SetForegroundWindow(hwnd);
            SetTimer(hwnd, kHandedWindowTimer, 1000, nullptr);  // a relaunched window gets its animations back
            return 0;
        case WM_CLOSE:
            // Queued Presents and GPU completion retirement still use this HWND.
            // Request message-loop exit first; kernel::Shutdown drains them while
            // the window is valid, then process teardown destroys the window.
            temp_recomp::FramePause::Release();  // a paused renderer must reach those presents
            PostQuitMessage(0);
            return 0;
        case WM_DESTROY:
            temp_recomp::FramePause::Release();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

std::filesystem::path ExeDir() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return std::filesystem::path(p).parent_path();
}

int Instance() {
    static const int n = [] {
        const wchar_t* p = std::wcsstr(GetCommandLineW(), L"--instance");
        return p ? std::max(0, std::min(8, _wtoi(p + 10))) : 0;
    }();
    return n;
}

void* Window() { return g_hwnd; }

std::recursive_mutex& UiLock() {
    static std::recursive_mutex m;
    return m;
}

void ApplyDisplay() { PostMessageW(g_hwnd, kApplyDisplay, 0, 0); }

void PausePress(temp_recomp::PauseAction action) { PostMessageW(g_hwnd, kPausePress, WPARAM(action), 0); }
void OpenGameWindow(bool apply) { SendMessageW(g_hwnd, kOpenWindow, apply, 0); }

void HandWindowOver() {
    if (g_hwnd) WindowAnimations(g_hwnd, false);
}

uint32_t PacingFrameCap() {
    return EffectiveFrameCap(TitleFrameCap(Get().fps_cap, kGame.frame_rates), g_benchmark_fps_cap);
}

void Pace() {
    static temp_recomp::Win32HostFramePacer pacer;
    const auto before = temp_recomp::DisplayPhase::Clock::now();
    const uint32_t cap = PacingFrameCap();
    const auto flip = temp_recomp::TitleDisplayPhase().TakeNextFlip();
    pacer.Pace(cap, flip);
    // A frame held for its flip follows the blanks; it must not move them.
    if (pacer.Target() != flip) temp_recomp::TitleDisplayPhase().Shown(before, pacer.Target(), cap);
}

}  // namespace app

// Configure after title initialization, before publishing the game thread.
static void ConfigureBenchmarkFrameCap() {
    int count = 0;
    LPWSTR* values = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!values) throw std::runtime_error("cannot parse startup arguments");
    struct Arguments { LPWSTR* values; ~Arguments() { LocalFree(values); } } owned{values};
    std::vector<std::wstring_view> args;
    for (int i = 0; i < count; ++i) args.emplace_back(values[i]);
    app::g_benchmark_fps_cap = app::ParseBenchmarkFrameCap(args, app::Instance());
    if (app::g_benchmark_fps_cap)
        LOGR("benchmark host frame cap: %u (0=unlimited); process-only; normal setting %u unchanged",
             *app::g_benchmark_fps_cap, app::Get().fps_cap);
}

// Select one original movie for a bounded developer playback test. No game hooks,
// decoder replacement, settings persistence or game-file modification.
static void ConfigureDeveloperCutscene() {
    int count=0;LPWSTR*values=CommandLineToArgvW(GetCommandLineW(),&count);
    if(!values)throw std::runtime_error("cannot parse startup arguments");
    struct Arguments{LPWSTR*values;~Arguments(){LocalFree(values);}}owned{values};
    bool found=false;
    for(int i=1;i<count;++i)if(std::wstring_view(values[i])==L"--dev-cutscene"){
        if(found||i+1==count)throw std::invalid_argument("--dev-cutscene needs one disc-relative .bik path");
        found=true;std::string path;
        for(wchar_t c:std::wstring_view(values[++i])){
            if(c>127)throw std::invalid_argument("developer movie paths must use ASCII disc filenames");
            path+=char(c);
        }
        kernel::DeveloperMovie().Select(path);
    }
    if(!found)return;
    const auto*disc=kernel::MountedDisc();
    if(!disc)throw std::invalid_argument("--dev-cutscene currently requires a read-only disc image");
    const auto*entry=disc->Find(kernel::DeveloperMovie().Path());uint8_t magic[3]{};
    if(!entry||entry->dir||disc->Read(*entry,0,magic,3)!=3||std::memcmp(magic,"BIK",3))throw std::invalid_argument("selected movie is missing or is not a Bink movie");
    LOGR("developer cutscene: first movie plays %s through the original game player",kernel::DeveloperMovie().Path().c_str());
}

namespace {

struct GameStartup {
    app::GameFiles game;
    bool splash = false;
    bool handover = false;
};

bool PrepareGame(void* context) {
    auto& startup = *static_cast<GameStartup*>(context);
    // one log a session: a relaunch into another image carries on its predecessor's
    bool relaunched = std::wcsstr(GetCommandLineW(), L"--relaunched") != nullptr;
    std::string log = app::kGame.log;
    if (app::Instance() > 1) log += "-" + std::to_string(app::Instance());
    logx::Init((app::ExeDir() / "logs").string(), log, relaunched);
    app::Load();
    if (!relaunched) temp_recomp::TitlePauseMenu().AnnounceAtStart(app::Get().start_notice_seconds);
    if (app::kGame.init) app::kGame.init();
    try { ConfigureBenchmarkFrameCap(); }
    catch (const std::exception& error) { LOGE("benchmark frame cap: %s", error.what()); return false; }
    if (relaunched) app::g_handed = temp_recomp::InheritedWindow();
    if (relaunched && !logx::kVerbose) LOGR("Relaunched: %s", IMAGE_XBE);
    else app::LogSystem();

    if (!app::FindGame(startup.game)) return false;
    try { ConfigureDeveloperCutscene(); }
    catch(const std::exception&error){LOGE("developer cutscene: %s",error.what());return false;}

    startup.splash = app::OpenSplash();
    startup.handover = app::StartHandover();
    return true;
}

bool StartGame(void* context, HWND window) {
    auto& startup = *static_cast<GameStartup*>(context);
    app::g_hwnd = window;
    // behind a splash the window stays hidden until the game's first frame; handed over, it is set up hidden
    if (startup.handover) {
        app::WindowAnimations(app::g_hwnd, false);  // before it is first shown
        app::ApplyNow();
    } else if (!startup.splash) {
        app::ApplyNow();
        ShowWindow(app::g_hwnd, app::OpenCommand());
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImGui_ImplWin32_Init(app::g_hwnd);

    input::Init();
    // Takes hold with the first frame after the pause: the renderer looks at it once a frame.
    temp_recomp::TitlePauseMenu().Add({"Render scale", app::RenderScaleText, [](int step) {
        using Menu = temp_recomp::PauseMenu;
        auto& scale = app::Get().render_scale;
        scale = Menu::StepChoice(Menu::kRenderScales, scale, step);
        app::Save();
    }});
    if (app::kGame.frame_rates.size() > 1)
        temp_recomp::TitlePauseMenu().Add({"Frame rate", [] { return temp_recomp::PauseMenu::RateText(app::Get().fps_cap); },
                                           [](int step) {
            auto& cap = app::Get().fps_cap;
            cap = temp_recomp::PauseMenu::StepRate(app::kGame.frame_rates, cap, step);
            app::Save();
        }});
    temp_recomp::TitlePauseMenu().Add({"Xbox blur filter",
                                       [] { return std::string(app::Get().xbox_blur ? "On" : "Off"); }, [](int) {
        app::Get().xbox_blur = !app::Get().xbox_blur;
        app::Save();
    }});
    temp_recomp::TitlePauseMenu().Add({"Boot notification", [] {
        const uint32_t seconds = app::Get().start_notice_seconds;
        return seconds ? std::to_string(seconds) + " secs" : std::string("Off");
    }, [](int step) {
        using Menu = temp_recomp::PauseMenu;
        auto& seconds = app::Get().start_notice_seconds;
        seconds = Menu::StepChoice(Menu::kAnnounceSeconds, seconds, step);
        app::Save();
    }});
    if (app::kGame.window) app::kGame.window(app::g_hwnd);
    std::wstring hdd = app::Instance() > 1 ? L"hdd" + std::to_wstring(app::Instance()) : L"hdd";
    if (app::Instance())
        SetWindowTextW(app::g_hwnd, (std::wstring(app::kGame.title) + L" [" + std::to_wstring(app::Instance()) + L"]").c_str());
    if (!kernel::BootOwnedImage(std::move(startup.game.xbe), kImageDiscPath, startup.game.dir.string(), (app::ExeDir() / hdd).string())) {
        MessageBoxW(app::g_hwnd, L"The game failed to start, see the log in the logs folder.", app::kGame.short_title,
                    MB_ICONERROR);
        if (app::g_mode_changed) ChangeDisplaySettingsW(nullptr, 0);
        return false;
    }
    return true;
}

void ReportWindowError(void*, const char* operation, DWORD error) {
    LOGE("host: %s failed (%lu)", operation, error);
    logx::Flush();
}

void FinishGame(void*, int code) {
    if (app::g_mode_changed) ChangeDisplaySettingsW(nullptr, 0);
    temp_recomp::RequestShutdown();
    temp_recomp::GuestCpu::Abandon();  // no stopped thread keeps a lock the rest needs
    audio::StopOutput();
    logx::Flush();
    kernel::Shutdown(code);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetUnhandledExceptionFilter(app::WriteCrashDump);
    std::signal(SIGABRT, [](int) { app::WriteCrashDump(nullptr); });
    GameStartup startup;
    const temp_recomp::WindowsGameHost host{app::kGame.name, app::kGame.title, 1, app::WndProc,
                                           PrepareGame, StartGame, ReportWindowError, FinishGame};
    return temp_recomp::RunWindowsGameHost(inst, host, &startup);
}
