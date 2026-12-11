// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/licenses/XboxXBERecomp/LICENSE for the accompanying notice.
#include "kernel_lifecycle.h"

#include "core/log.h"
#include "filesystem_services.h"
#include "kernel_boot_data.h"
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
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <utility>

#include "disc_image_paths.h"

namespace kernel {

const char* ImageExe(std::string xbe_path) {
    return temp_recomp::LaunchImageExe(std::move(xbe_path), GetKernelLifecycleServices().images);
}

std::wstring HandoverEvent(unsigned long process) {
#ifdef _WIN32
    return temp_recomp::RelaunchReadyEventName(GetKernelLifecycleServices().game_name, process);
#else
    return L"Local\\" + std::wstring(GetKernelLifecycleServices().game_name) + L"Handover-" + std::to_wstring(process);
#endif
}

namespace {

// Hands over to exe and ends this process; page is its launch data, empty for none.
[[noreturn]] void ReplaceProcess(const char* exe, std::string_view page) {
#ifdef _WIN32
    try {
        const auto host = GetKernelLifecycleServices();
        const auto start = std::chrono::steady_clock::now();
        const auto result = temp_recomp::RelaunchWindowsImage(
            std::wstring(exe, exe + std::strlen(exe)), host.game_name, page, host.release_ports,
            host.window ? host.window() : nullptr);
        // from the start of the new instance until its window shows its first frames
        if (result.state == temp_recomp::RelaunchState::Ready)
            LOGR("relaunch: %s.exe took over after %lld ms", exe,
                 static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - start).count()));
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
    StopKernelClock();
    logx::Flush();
    std::_Exit(0);
#else
    char self[4096];
    const ssize_t n = readlink("/proc/self/exe", self, sizeof(self));
    if (n <= 0 || size_t(n) == sizeof(self)) Shutdown(1);
    std::string path(self, size_t(n));
    path = path.substr(0, path.find_last_of('/') + 1) + exe;
    try {
        if (!page.empty()) temp_recomp::ReplaceFileContents(g_launch_file, page);
    } catch (const std::runtime_error& failure) {
        LOGE("relaunch: could not save launch data in %s: %s", g_launch_file.c_str(), failure.what());
        Shutdown(1);
    }
    execl(path.c_str(), path.c_str(), nullptr);
    LOGE("relaunch: cannot start %s (errno %d)", path.c_str(), errno);
    Shutdown(1);
#endif
}

}  // namespace

void Relaunch(const char* exe, std::string_view page) {
    temp_recomp::RequestReset();
    WritePersistedDisplay();
    logx::Flush();
    ReplaceProcess(exe, page);
}

void Restart(const char* exe) {
    LOGI("restart: %s.exe starts over", exe);
    temp_recomp::RequestReset();
    logx::Flush();
    ReplaceProcess(exe, {});
}

void Shutdown(int code) {
    temp_recomp::RequestShutdown(); // publish before canceling any in-flight native work
    const auto host = GetKernelLifecycleServices();
    if (host.stop_input_polling) host.stop_input_polling();
    host.stop_gpu_callbacks();
    host.stop_shader_preparation();
    if (code == 0 && host.maintain_shader_archive) {
        const auto archived = host.maintain_shader_archive();
        LOGR("native shader archive: folded %u entries", archived);
    }
    StopKernelClock();
    ReportChunkStorage();
    LOGR("Exit (%d)", code);
    logx::Flush();
    std::_Exit(code);
}

}  // namespace kernel
