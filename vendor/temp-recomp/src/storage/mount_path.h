#pragma once

// Mount-name rules adapted from XboxXBERecomp runtime/kernel/files.cpp
// (MIT, Copyright (c) 2026 TGP482). Full notice: vendor/licenses/XboxXBERecomp/LICENSE.
#include <cctype>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>

namespace temp_recomp::storage {

inline std::string NormalizeMountPath(std::string path) {
    size_t length = 0;
    for (char ch : path) {
        if (ch == '/') ch = '\\';
        if (ch == '\\' && length && path[length - 1] == '\\') continue;
        path[length++] = ch;
    }
    if (length > 1 && path[length - 1] == '\\') --length;
    path.resize(length);
    return path;
}

// Only the mount name or alias participates in case folding. Keep the file
// suffix in its original spelling for the disc index and host filesystem.
inline bool MatchesFoldedMountPrefix(std::string_view path, std::string_view prefix) {
    if (path.size() < prefix.size() ||
        (path.size() != prefix.size() && path[prefix.size()] != '\\'))
        return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (static_cast<char>(std::toupper(static_cast<unsigned char>(path[i]))) != prefix[i])
            return false;
    }
    return true;
}

// Borrow a canonical request until an alias actually rewrites its prefix.
inline void ExpandMountAliases(std::string_view& path, std::string& storage,
                               const std::map<std::string, std::string>& aliases) {
    for (int depth = 0; depth < 8; ++depth) {
        auto match = aliases.begin();
        for (; match != aliases.end(); ++match)
            if (MatchesFoldedMountPrefix(path, match->first)) break;
        if (match == aliases.end()) return;
        if (path.data() == storage.data()) {
            storage.replace(0, match->first.size(), match->second);
        } else {
            const auto suffix = path.substr(match->first.size());
            storage.reserve(match->second.size() + suffix.size());
            storage.assign(match->second);
            storage.append(suffix);
        }
        path = storage;
    }
}

inline void ExpandMountAliases(std::string& path, const std::map<std::string, std::string>& aliases) {
    std::string_view view = path;
    ExpandMountAliases(view, path, aliases);
}

} // namespace temp_recomp::storage
