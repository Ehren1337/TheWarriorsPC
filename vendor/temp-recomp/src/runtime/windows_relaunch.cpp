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

#include "windows_relaunch.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstring>
#include <limits>
#include <memory>
#include <type_traits>

namespace temp_recomp {
namespace {

constexpr std::wstring_view PageArgument = L"--temp-recomp-launch-page=";
constexpr std::wstring_view Separators = L" \t";
constexpr DWORD HandoverTimeoutMs = 15000;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

std::wstring_view Arguments(std::wstring_view command) {
    if (command.empty()) return {};
    const auto end = command.front() == L'"' ? command.find(L'"', 1) : command.find_first_of(Separators);
    if (end == std::wstring_view::npos) return {};
    return command.substr(end + (command.front() == L'"'));
}

RelaunchResult Failure(const char* operation, DWORD error = GetLastError()) {
    return {RelaunchState::Failed, operation, error};
}

constexpr DWORD HandedWindowFlags = STARTF_USEPOSITION | STARTF_USESIZE | STARTF_USESHOWWINDOW;

// The window's restored rectangle and show state, in the child's STARTUPINFO. The game window is
// created at a given place, so Windows itself takes no position or size from it.
void HandWindow(HWND window, STARTUPINFOW& startup) {
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (!window || !GetWindowPlacement(window, &placement)) return;
    const RECT& r = placement.rcNormalPosition;
    if (r.right <= r.left || r.bottom <= r.top) return;
    const bool maximized = placement.showCmd == SW_SHOWMAXIMIZED ||
                           (placement.showCmd == SW_SHOWMINIMIZED && (placement.flags & WPF_RESTORETOMAXIMIZED));
    startup.dwFlags |= HandedWindowFlags;
    startup.dwX = static_cast<DWORD>(r.left);
    startup.dwY = static_cast<DWORD>(r.top);
    startup.dwXSize = static_cast<DWORD>(r.right - r.left);
    startup.dwYSize = static_cast<DWORD>(r.bottom - r.top);
    startup.wShowWindow = static_cast<WORD>(maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
}

} // namespace

std::optional<HandedWindow> InheritedWindow() {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    GetStartupInfoW(&startup);
    if ((startup.dwFlags & HandedWindowFlags) != HandedWindowFlags || !startup.dwXSize || !startup.dwYSize ||
        startup.dwXSize > 0x7FFFFFFFu || startup.dwYSize > 0x7FFFFFFFu)
        return std::nullopt;
    HandedWindow window;
    window.left = static_cast<LONG>(startup.dwX);
    window.top = static_cast<LONG>(startup.dwY);
    window.right = window.left + static_cast<LONG>(startup.dwXSize);
    window.bottom = window.top + static_cast<LONG>(startup.dwYSize);
    window.maximized = startup.wShowWindow == SW_SHOWMAXIMIZED;
    return window;
}

std::wstring RelaunchReadyEventName(std::wstring_view game, unsigned long process_id) {
    return L"Local\\" + std::wstring(game) + L"Handover-" + std::to_wstring(process_id);
}

InheritedLaunchPage ReadInheritedLaunchPage(std::array<uint8_t, LaunchPageBytes>& page) {
    const auto args = Arguments(GetCommandLineW());
    const auto first = args.find_first_not_of(Separators);
    if (first == std::wstring_view::npos || !args.substr(first).starts_with(PageArgument))
        return InheritedLaunchPage::Absent;
    const auto value_start = first + PageArgument.size();
    const auto payload = args.substr(value_start, args.find_first_of(Separators, value_start) - value_start);
    if (payload.empty()) return InheritedLaunchPage::Invalid;
    uintptr_t value = 0;
    for (wchar_t c : payload) {
        if (c < L'0' || c > L'9') return InheritedLaunchPage::Invalid;
        const auto digit = static_cast<uintptr_t>(c - L'0');
        if (value > (std::numeric_limits<uintptr_t>::max() - digit) / 10)
            return InheritedLaunchPage::Invalid;
        value = value * 10 + digit;
    }
    auto mapping = reinterpret_cast<HANDLE>(value);
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, page.size());
    if (!view) return InheritedLaunchPage::Invalid;
    std::memcpy(page.data(), view, page.size());
    const bool unmapped = UnmapViewOfFile(view) != 0;
    const bool closed = CloseHandle(mapping) != 0;
    return unmapped && closed ? InheritedLaunchPage::Read : InheritedLaunchPage::Invalid;
}

RelaunchResult RelaunchWindowsImage(std::wstring_view image, std::wstring_view game,
                                   std::string_view page, void (*release_ports)(), void* window) {
    if (!page.empty() && page.size() != LaunchPageBytes) return Failure("validate launch page", ERROR_INVALID_DATA);
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (!length) return Failure("read executable path");
        if (length < path.size()) {
            path.resize(path.rfind(L'\\', length - 1) + 1);
            break;
        }
        if (path.size() >= 32768) return Failure("read executable path", ERROR_INSUFFICIENT_BUFFER);
        path.resize(path.size() * 2);
    }
    path.append(image);
    path.append(L".exe");

    // Without a page the replacement boots as from a cold start and inherits nothing.
    Handle section(nullptr, CloseHandle), child_section(nullptr, CloseHandle);
    HANDLE inherited = nullptr;
    if (!page.empty()) {
        section.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, LaunchPageBytes, nullptr));
        if (!section) return Failure("allocate launch page");
        void* view = MapViewOfFile(section.get(), FILE_MAP_WRITE, 0, 0, page.size());
        if (!view) return Failure("map launch page");
        std::memcpy(view, page.data(), page.size());
        if (!UnmapViewOfFile(view)) return Failure("unmap launch page");

        const HANDLE parent = GetCurrentProcess();
        if (!DuplicateHandle(parent, section.get(), parent, &inherited, FILE_MAP_READ, TRUE, 0))
            return Failure("prepare read-only launch page");
        child_section.reset(inherited);
    }

    auto args = Arguments(GetCommandLineW());
    const auto first = args.find_first_not_of(Separators);
    if (first != std::wstring_view::npos && args.substr(first).starts_with(PageArgument)) {
        const auto next = args.find_first_of(Separators, first);
        args = next == std::wstring_view::npos ? std::wstring_view{} : args.substr(next);
    }
    std::wstring command = L"\"" + path + L"\"";
    if (inherited) {
        command.append(L" ");
        command.append(PageArgument);
        command.append(std::to_wstring(reinterpret_cast<uintptr_t>(inherited)));
    }
    command.append(args);
    if (args.find(L"--relaunched") == std::wstring_view::npos) command.append(L" --relaunched");

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup.StartupInfo);
    HandWindow(static_cast<HWND>(window), startup.StartupInfo);
    std::unique_ptr<void, decltype(&LocalFree)> attributes(nullptr, LocalFree);
    std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                    decltype(&DeleteProcThreadAttributeList)> initialized(nullptr, DeleteProcThreadAttributeList);
    if (inherited) {
        SIZE_T attribute_bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_bytes);
        if (!attribute_bytes) return Failure("size inherited handle list");
        attributes.reset(LocalAlloc(LMEM_FIXED, attribute_bytes));
        if (!attributes) return Failure("allocate inherited handle list");
        auto* list = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.get());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &attribute_bytes))
            return Failure("initialize inherited handle list");
        initialized.reset(list);
        if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       &inherited, sizeof(inherited), nullptr, nullptr))
            return Failure("set inherited handle list");
        startup.StartupInfo.cb = sizeof(startup);
        startup.lpAttributeList = list;
    }
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, inherited != nullptr,
                        CREATE_SUSPENDED | (inherited ? EXTENDED_STARTUPINFO_PRESENT : 0), nullptr, nullptr,
                        &startup.StartupInfo, &child))
        return Failure("start replacement executable");
    Handle process(child.hProcess, CloseHandle);
    Handle thread(child.hThread, CloseHandle);
    auto abort_suspended = [](HANDLE handle) { TerminateProcess(handle, ERROR_PROCESS_ABORTED); };
    std::unique_ptr<void, decltype(abort_suspended)> suspended(process.get(), abort_suspended);
    child_section.reset();
    section.reset();

    const auto event_name = RelaunchReadyEventName(game, child.dwProcessId);
    Handle ready(CreateEventW(nullptr, TRUE, FALSE, event_name.c_str()), CloseHandle);
    const DWORD event_status = GetLastError();
    if (!ready || event_status == ERROR_ALREADY_EXISTS)
        return Failure("create child readiness event", event_status);
    AllowSetForegroundWindow(child.dwProcessId);
    release_ports();
    if (ResumeThread(thread.get()) == DWORD(-1))
        return Failure("resume replacement executable");
    suspended.release();

    HANDLE waits[] = {ready.get(), process.get()};
    switch (WaitForMultipleObjects(2, waits, FALSE, HandoverTimeoutMs)) {
        case WAIT_OBJECT_0: return {RelaunchState::Ready, nullptr, 0};
        case WAIT_OBJECT_0 + 1: {
            DWORD exit_code = 0;
            if (!GetExitCodeProcess(process.get(), &exit_code)) return Failure("read replacement exit code");
            return Failure("replacement exited before presenting", exit_code ? exit_code : ERROR_PROCESS_ABORTED);
        }
        case WAIT_TIMEOUT: return {RelaunchState::WaitingForChild, nullptr, 0};
        default: return Failure("wait for replacement executable");
    }
}

} // namespace temp_recomp
