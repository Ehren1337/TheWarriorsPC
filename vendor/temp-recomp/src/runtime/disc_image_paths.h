// Paths of the recompiled images on a game disc: which executable a launch path starts, and which disc
// folder an image is started from (XAPI maps D: there).
#pragma once

#include <cctype>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace temp_recomp {

// The executable for a launch path. Table entries are lower case disc paths ("xdemos\xdemos.xbe") or bare
// file names ("default.xbe"); the longest one that ends the path at a folder boundary wins, so an entry
// naming the disc folder beats a bare file name. A launch page names the device and the image apart
// ("\Device\CdRom0;XDemos\XDemos.xbe").
inline const char* LaunchImageExe(std::string path, std::span<const std::pair<const char*, const char*>> images) {
    for (char& c : path) c = c == ';' ? '\\' : char(std::tolower(static_cast<uint8_t>(c)));
    const char* best = nullptr;
    size_t best_length = 0;
    for (const auto& [xbe, exe] : images) {
        const size_t n = std::strlen(xbe);
        if (n > best_length && path.size() >= n && path.compare(path.size() - n, n, xbe) == 0 &&
            (path.size() == n || path[path.size() - n - 1] == '\\')) {
            best = exe;
            best_length = n;
        }
    }
    return best;
}

// The disc folder of an image path, with a leading backslash; empty for an image at the disc root.
inline std::string DiscImageFolder(std::string_view image_path) {
    const size_t end = image_path.find_last_of('\\');
    return end == std::string_view::npos ? std::string() : "\\" + std::string(image_path.substr(0, end));
}

}  // namespace temp_recomp
