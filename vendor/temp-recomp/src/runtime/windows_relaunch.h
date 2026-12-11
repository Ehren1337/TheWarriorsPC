#pragma once

#include "../storage/persisted_launch_page.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace temp_recomp {

enum class InheritedLaunchPage { Absent, Read, Invalid };

InheritedLaunchPage ReadInheritedLaunchPage(std::array<uint8_t, LaunchPageBytes>& page);

enum class RelaunchState { Ready, WaitingForChild, Failed };

struct RelaunchResult {
    RelaunchState state;
    const char* operation;
    unsigned long error;
};

// The replacement starts suspended. The host releases its ports after Windows
// has prepared the child and before the child can enter its own boot sequence.
// An empty page starts it without launch data, as from a cold start. With a
// window (HWND) the replacement learns where that window is and how it is shown.
RelaunchResult RelaunchWindowsImage(std::wstring_view image, std::wstring_view game,
                                   std::string_view page, void (*release_ports)(),
                                   void* window = nullptr);

// The outgoing instance's window, for the replacement to open as it was: its
// restored rectangle in workspace coordinates, as GetWindowPlacement gives it,
// and whether it was maximized. It travels in the child's STARTUPINFO, so it
// belongs to that one process and is not carried into later command lines.
struct HandedWindow {
    long left = 0, top = 0, right = 0, bottom = 0;
    bool maximized = false;
};
// The window this process was handed at its start, if any
std::optional<HandedWindow> InheritedWindow();

std::wstring RelaunchReadyEventName(std::wstring_view game, unsigned long process_id);

} // namespace temp_recomp
