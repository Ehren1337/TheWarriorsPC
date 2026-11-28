#pragma once

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <vector>

namespace temp_recomp::storage {

// Reuse the caller's listing storage. A failure to start or continue enumeration
// invalidates the whole snapshot so partial results are never published.
template<class Matches>
std::error_code ReadHostDirectoryEntries(const std::filesystem::path& path,
                                        std::vector<std::filesystem::directory_entry>& entries,
                                        Matches&& matches) {
    entries.clear();
    std::error_code error;
    for (std::filesystem::directory_iterator entry(path, error), end;
         !error && entry != end; entry.increment(error)) {
        if (matches(*entry)) entries.push_back(*entry);
    }
    if (error) entries.clear();
    else std::sort(entries.begin(), entries.end());
    return error;
}

} // namespace temp_recomp::storage
