// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/xbox-xbe-recomp/LICENSE for the accompanying notice.
#include "kernel_lifecycle.h"

#include "core/log.h"
#include "filesystem_services.h"
#include "kernel_launch_state.h"
#include "shutdown_state.h"

#ifdef _WIN32
#include "windows_relaunch.h"
#else
#include "../storage/atomic_file_output.h"

#include <cerrno>
#include <unistd.h>
#endif

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <exception>

namespace kernel {

const char* ImageExe(std::string xbe_path) {
    for (char& c : xbe_path) c = char(std::tolower(uint8_t(c)));
    for (auto& [xbe, exe] : GetKernelLifecycleServices().images) {
        size_t n = std::strlen(xbe);
        if (xbe_path.size() >= n && xbe_path.compare(xbe_path.size() - n, n, xbe) == 0 &&
            (xbe_path.size() == n || xbe_path[xbe_path.size() - n - 1] == '\\' || xbe_path[xbe_path.size() - n - 1] == ';'))
            return exe;
    }
    return nullptr;
}

std::wstring HandoverEvent(unsigned long process) {
#ifdef _WIN32
    return temp_recomp::RelaunchReadyEventName(GetKernelLifecycleServices().game_name, process);
#else
    return L"Local\\" + std::wstring(GetKernelLifecycleServices().game_name) + L"Handover-" + std::to_wstring(process);
#endif
}

void Relaunch(const char* exe, std::string_view page) {
    temp_recomp::RequestReset();
    logx::Flush();
#ifdef _WIN32
    try {
        const auto host = GetKernelLifecycleServices();
        const auto result = temp_recomp::RelaunchWindowsImage(
            std::wstring(exe, exe + std::strlen(exe)), host.game_name, page, host.release_ports);
        if (result.state == temp_recomp::RelaunchState::Failed) {
            LOGE("relaunch: %s for %s.exe failed (%lu)", result.operation, exe, result.error);
            Shutdown(1);
        }
        if (result.state == temp_recomp::RelaunchState::WaitingForChild)
            LOGW("relaunch: %s.exe has yet to present its first frames", exe);
    } catch (const std::exception& failure) {
        LOGE("relaunch: %s.exe: %s", exe, failure.what());
        Shutdown(1);
    }
    logx::Flush();
    std::_Exit(0);
#else
    char self[4096];
    const ssize_t n = readlink("/proc/self/exe", self, sizeof(self));
    if (n <= 0 || size_t(n) == sizeof(self)) Shutdown(1);
    std::string path(self, size_t(n));
    path = path.substr(0, path.find_last_of('/') + 1) + exe;
    try {
        temp_recomp::ReplaceFileContents(g_launch_file, page);
    } catch (const std::runtime_error& failure) {
        LOGE("relaunch: could not save launch data in %s: %s", g_launch_file.c_str(), failure.what());
        Shutdown(1);
    }
    execl(path.c_str(), path.c_str(), nullptr);
    LOGE("relaunch: cannot start %s (errno %d)", path.c_str(), errno);
    Shutdown(1);
#endif
}

void Shutdown(int code) {
    temp_recomp::RequestShutdown(); // publish before canceling any in-flight native work
    const auto host = GetKernelLifecycleServices();
    host.stop_gpu_callbacks();
    host.stop_shader_preparation();
    if (code == 0 && host.maintain_shader_archive) {
        const auto archived = host.maintain_shader_archive();
        LOGR("native shader archive: folded %u entries", archived);
    }
    ReportChunkStorage();
    LOGR("Exit (%d)", code);
    logx::Flush();
    std::_Exit(code);
}

}  // namespace kernel
