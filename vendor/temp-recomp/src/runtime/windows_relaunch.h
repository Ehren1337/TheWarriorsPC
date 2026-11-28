#pragma once

#include "../storage/persisted_launch_page.h"

#include <array>
#include <cstdint>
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
RelaunchResult RelaunchWindowsImage(std::wstring_view image, std::wstring_view game,
                                   std::string_view page, void (*release_ports)());

std::wstring RelaunchReadyEventName(std::wstring_view game, unsigned long process_id);

} // namespace temp_recomp
