#pragma once

// Case-correction fallback adapted from XboxXBERecomp runtime/kernel/files.cpp
// (MIT, Copyright (c) 2026 TGP482). Full notice: vendor/xbox-xbe-recomp/LICENSE.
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

inline std::filesystem::path ResolveHostPath(std::filesystem::path root,
                                             std::string_view path,
                                             std::filesystem::file_status* regular_file = nullptr) {
    namespace fs = std::filesystem;
    // Only the final exact match can supply a regular-file status for this request.
    if (regular_file) *regular_file = {};
    const auto exists = [](const fs::path& path, std::error_code& error, fs::file_status* result) {
        if (!result) return fs::exists(path, error);
        const auto status = fs::status(path, error);
        if (fs::status_known(status)) error.clear();
        if (fs::is_regular_file(status)) *result = status;
        return fs::exists(status);
    };
    const auto first = TakeHostPathComponent(path);
    if (first.empty()) return root;

    fs::path absent;
    if (!path.empty()) {
        fs::path exact = root;
        auto rest = path;
        auto part = first;
        for (; !part.empty() && part != ".."; part = TakeHostPathComponent(rest))
            if (part != ".") exact /= part;

        // A complete host match needs only one metadata query. Parent steps
        // keep the walk below because it folds case before stepping upward.
        if (part.empty()) {
            std::error_code error;
            if (exists(exact, error, regular_file)) return exact;
            if (!error) absent = std::move(exact);
        }
    }

    const auto uppercase = [](std::string name) {
        for (char& ch : name)
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        return name;
    };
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
        const std::string wanted = uppercase(std::string(part));
        for (const auto& entry : fs::directory_iterator(current, error)) {
            if (uppercase(entry.path().filename().string()) == wanted) {
                direct = entry.path();
                break;
            }
        }
        current = std::move(direct);
    }
    return current;
}

} // namespace temp_recomp::storage
