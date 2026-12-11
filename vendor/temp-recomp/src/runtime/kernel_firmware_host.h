#pragma once

#include <string>
#include <string_view>

namespace kernel {

// The host resolves configured images and owns the process handoff and exit.
const char* ImageExe(std::string xbe_path);
[[noreturn]] void Relaunch(const char* exe, std::string_view page);
// The console's reset button: exe starts over in a new process without launch data, and this one ends.
[[noreturn]] void Restart(const char* exe);
[[noreturn]] void Shutdown(int code);

}  // namespace kernel
