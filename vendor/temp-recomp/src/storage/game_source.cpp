// Adapted from XboxXBERecomp runtime/app/game_files.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/xbox-xbe-recomp/LICENSE for the accompanying notice.
#include "game_source.h"

#include "../runtime/console_sha1.h"
#ifdef _WIN32
#include "xbe_identity_win.h"
#endif

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>
#include <utility>

namespace temp_recomp::storage {
namespace {

namespace fs = std::filesystem;

fs::path FindAssets(fs::path directory) {
    std::error_code error;
    for (int depth = 0; depth < 6; ++depth) {
        auto assets = directory / "assets";
        if (fs::is_directory(assets, error)) return assets;
        if (!directory.has_parent_path() || directory.parent_path() == directory) break;
        directory = directory.parent_path();
    }
    return {};
}

bool IsIso(const fs::path& path) {
    const auto extension = path.extension().native();
    return extension.size() == 4 && extension[0] == '.' &&
           (extension[1] == 'i' || extension[1] == 'I') &&
           (extension[2] == 's' || extension[2] == 'S') &&
           (extension[3] == 'o' || extension[3] == 'O');
}

std::string ImageSha1(const std::vector<uint8_t>& image) {
    std::array<uint8_t, 20> digest{};
#ifdef _WIN32
    if (!TryNativeXbeSha1(image, digest))
#endif
    {
        alignas(8) uint8_t context[128];
        crypto::ShaInit(context);
        crypto::ShaUpdate(context, image.data(), image.size());
        crypto::ShaFinal(context, digest.data());
    }
    constexpr char digits[] = "0123456789abcdef";
    std::string hex(digest.size() * 2, '\0');
    for (size_t i = 0; i < digest.size(); ++i) {
        hex[2 * i] = digits[digest[i] >> 4];
        hex[2 * i + 1] = digits[digest[i] & 15];
    }
    return hex;
}

bool ReadHostImage(const fs::path& path, std::vector<uint8_t>& image) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    const std::streamoff bytes = file.tellg();
    if (bytes < 0 || std::uintmax_t(bytes) > image.max_size() ||
        bytes > (std::numeric_limits<std::streamsize>::max)()) return false;
    if (!file.seekg(0)) return false;

    image.resize(static_cast<size_t>(bytes));
    if (bytes && !file.read(reinterpret_cast<char*>(image.data()), static_cast<std::streamsize>(bytes)))
        return false;
    // A file that grew during the read is not an exact copy of the hashed bytes.
    return file.peek() == std::char_traits<char>::eof() && !file.bad();
}

}  // namespace

GameSource FindGameSource(const fs::path& executable_directory, const std::optional<fs::path>& override_path,
                          std::string_view image_name, std::string_view expected_sha1, GameSourceReport report) {
    const auto emit = [&](GameSourceEvent event, const fs::path& source, std::string_view detail = {}) {
        if (report) report(event, source, detail);
    };
    std::error_code error;
    fs::path directory;
    bool explicit_disc = false;
    if (override_path) {
        if (override_path->is_absolute())
            explicit_disc = fs::is_regular_file(*override_path, error);
        if (explicit_disc)
            directory = override_path->parent_path();
        else if (override_path->is_absolute() && fs::is_directory(*override_path, error))
            directory = *override_path;
        else {
            emit(GameSourceEvent::InvalidOverride, *override_path);
            return {};
        }
    } else {
        directory = FindAssets(executable_directory);
        if (directory.empty()) return {};
    }

    GameSource selected;
    auto consider = [&](const fs::path& source, std::vector<uint8_t> image, std::unique_ptr<kernel::Disc> disc) {
        const std::string sha = ImageSha1(image);
        const bool exact = sha == expected_sha1;
        emit(exact ? GameSourceEvent::ExactImage : GameSourceEvent::DifferentImage, source, sha);
        if (exact || selected.match == GameSourceMatch::Missing)
            selected = {exact ? GameSourceMatch::Exact : GameSourceMatch::DifferentRelease,
                        directory, source, std::move(image), std::move(disc)};
        return exact;
    };
    auto inspect_disc = [&](const fs::path& path) {
        auto disc = std::make_unique<kernel::Disc>();
        std::string reason;
        if (!disc->Open(path, reason)) {
            emit(GameSourceEvent::DiscOpenFailed, path, reason);
            return false;
        }
        std::vector<uint8_t> image;
        if (!disc->Load(image_name, image)) {
            emit(GameSourceEvent::ImageMissing, path);
            return false;
        }
        return consider(path, std::move(image), std::move(disc));
    };

    if (explicit_disc) {
        inspect_disc(*override_path);
        return selected;
    }

    std::vector<uint8_t> extracted;
    if (ReadHostImage(directory / image_name, extracted) && consider(directory, std::move(extracted), nullptr))
        return selected;

    std::vector<fs::path> images;
    for (fs::directory_iterator it(directory, error), end; it != end; it.increment(error)) {
        if (IsIso(it->path()) && it->is_regular_file(error)) images.push_back(it->path());
    }
    std::sort(images.begin(), images.end());
    for (const auto& image : images)
        if (inspect_disc(image)) break;
    return selected;
}

}  // namespace temp_recomp::storage
