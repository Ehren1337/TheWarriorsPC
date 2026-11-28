#pragma once

#include <string>
#include <string_view>

namespace kernel {

// The host resolves configured images and owns the process handoff and exit.
const char* ImageExe(std::string xbe_path);
[[noreturn]] void Relaunch(const char* exe, std::string_view page);
[[noreturn]] void Shutdown(int code);

}  // namespace kernel
