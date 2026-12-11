#pragma once

// Case-correction fallback adapted from XboxXBERecomp runtime/kernel/files.cpp
// (MIT, Copyright (c) 2026 TGP482). Full notice: vendor/licenses/XboxXBERecomp/LICENSE.
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace temp_recomp::storage {

inline std::string_view TakeHostPathComponent(std::string_view& path) noexcept {
    while (!path.empty() && path.front() == '\\') path.remove_prefix(1);
    const auto part = path.substr(0, path.find('\\'));
    path.remove_prefix(part.size());
    while (!path.empty() && path.front() == '\\') path.remove_prefix(1);
    return part;
}

struct ExactHostFileProbe {
    enum class Result { Unknown, Missing, Regular };
    Result (*check)(const std::filesystem::path&, void*) = nullptr;
    void* context = nullptr;
};

inline std::filesystem::path ResolveHostPath(std::filesystem::path root,
                                             std::string_view path,
                                             std::filesystem::file_status* regular_file = nullptr,
                                             ExactHostFileProbe probe = {}) {
    namespace fs = std::filesystem;
    // Only the final exact match can supply a regular-file status for this request.
    if (regular_file) *regular_file = {};
    const auto exists = [probe](const fs::path& path, std::error_code& error,
                                fs::file_status* result, bool* missing_filename = nullptr) {
        if (result && probe.check) {
            switch (probe.check(path, probe.context)) {
                case ExactHostFileProbe::Result::Regular:
                    *result = fs::file_status(fs::file_type::regular);
                    error.clear();
                    return true;
                case ExactHostFileProbe::Result::Missing:
                    error.clear();
                    return false;
                case ExactHostFileProbe::Result::Unknown:
                    break;
            }
        }
        const auto status = fs::status(path, error);
#if defined(_WIN32) && defined(_MSVC_STL_VERSION)
        // MSVC reports the original Win32 error. A missing parent uses
        // ERROR_PATH_NOT_FOUND and still needs the component-by-component walk.
        if (missing_filename) {
            constexpr int kFileNotFound = 2; // ERROR_FILE_NOT_FOUND
            *missing_filename = error == std::error_code(kFileNotFound, std::system_category());
        }
#else
        (void)missing_filename;
#endif
        if (fs::status_known(status)) error.clear();
        if (result && fs::is_regular_file(status)) *result = status;
        return fs::exists(status);
    };
    const auto first = TakeHostPathComponent(path);
    if (first.empty()) return root;

    const auto uppercase = [](std::string name) {
        for (char& ch : name)
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        return name;
    };
    const auto match_case = [&uppercase](fs::directory_iterator entries, std::string_view component, fs::path direct) {
        const auto wanted = uppercase(std::string(component));
        for (const auto& entry : entries)
            if (uppercase(entry.path().filename().string()) == wanted)
                return entry.path();
        return direct;
    };

    fs::path absent;
    if (!path.empty()) {
        fs::path exact = root;
        auto rest = path;
        auto part = first;
        std::string_view filename;
        size_t depth = 0;
        for (; !part.empty() && part != ".."; part = TakeHostPathComponent(rest)) {
            if (part == ".") continue;
            exact /= part;
            filename = part;
            ++depth;
        }

        // A complete host match needs only one metadata query. Parent steps
        // keep the walk below because it folds case before stepping upward.
        if (part.empty()) {
            std::error_code error;
            bool missing_filename = false;
            if (exists(exact, error, regular_file, &missing_filename)) return exact;
            if (!error) {
                if (missing_filename && depth >= 3) {
                    // Opening the exact parent establishes all preceding
                    // components and supplies the entries for the case match.
                    auto entries = fs::directory_iterator(exact.parent_path(), error);
                    if (!error) return match_case(std::move(entries), filename, std::move(exact));
                }
                absent = std::move(exact);
            }
        }
    }

    fs::path current = std::move(root);
    for (auto part = first; !part.empty(); part = TakeHostPathComponent(path)) {
        if (part == ".") continue;
        if (part == "..") {
            current = current.parent_path();
            continue;
        }
        fs::path direct = current / part;
        std::error_code error;
        // Reuse a confirmed miss only when preceding components retained
        // their spelling. Enumeration can still find another casing.
        auto* final_status = path.empty() ? regular_file : nullptr;
        if ((absent.empty() || direct != absent) && exists(direct, error, final_status)) {
            current = std::move(direct);
            continue;
        }
        current = match_case(fs::directory_iterator(current, error), part, std::move(direct));
    }
    return current;
}

} // namespace temp_recomp::storage
