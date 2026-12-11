// Adapted from XboxXBERecomp runtime/app/game_files.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/licenses/XboxXBERecomp/LICENSE for the accompanying notice.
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

enum class DiscExtension { Other, Iso, Xiso };

DiscExtension DiscImageExtension(const fs::path& path) {
    const auto extension = path.extension().native();
    const bool xiso = extension.size() == 5 && (extension[1] == 'x' || extension[1] == 'X');
    const size_t first = xiso ? 2 : 1;
    if (extension.size() != first + 3 || extension[0] != '.' ||
        (extension[first] != 'i' && extension[first] != 'I') ||
        (extension[first + 1] != 's' && extension[first + 1] != 'S') ||
        (extension[first + 2] != 'o' && extension[first + 2] != 'O')) return DiscExtension::Other;
    return xiso ? DiscExtension::Xiso : DiscExtension::Iso;
}

std::string ImageSha1(std::span<const uint8_t> image) {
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

bool ReadHostImage(const fs::path& path, XbeImageBytes& image) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    const std::streamoff bytes = file.tellg();
    if (bytes < 0 || std::uintmax_t(bytes) > std::vector<uint8_t>().max_size() ||
        bytes > (std::numeric_limits<std::streamsize>::max)()) return false;
    if (!file.seekg(0)) return false;

    auto input = XbeImageBytes::Allocate(static_cast<size_t>(bytes));
    if (bytes && !file.read(reinterpret_cast<char*>(input.data()), static_cast<std::streamsize>(bytes)))
        return false;
    // A file that grew during the read is not an exact copy of the hashed bytes.
    if (file.peek() != std::char_traits<char>::eof() || file.bad()) return false;
    image = std::move(input);
    return true;
}

}  // namespace

GameSource FindGameSource(const fs::path& executable_directory, const std::optional<fs::path>& override_path,
                          std::string_view image_name, std::string_view expected_sha1, GameSourceReport report) {
    const auto emit = [&](GameSourceEvent event, const fs::path& source, std::string_view detail = {}) {
        if (report) report(event, source, detail);
    };
    GameSource selected;
    const auto consider = [&](const fs::path& directory, const fs::path& source, XbeImageBytes image,
                              std::unique_ptr<kernel::Disc> disc) {
        const std::string sha = ImageSha1(image.View());
        const bool exact = sha == expected_sha1;
        emit(exact ? GameSourceEvent::ExactImage : GameSourceEvent::DifferentImage, source, sha);
        if (exact || selected.match == GameSourceMatch::Missing)
            selected = {exact ? GameSourceMatch::Exact : GameSourceMatch::DifferentRelease,
                        directory, source, std::move(image), std::move(disc)};
        return exact;
    };
    const auto inspect_disc = [&](const fs::path& directory, const fs::path& path) {
        auto disc = std::make_unique<kernel::Disc>();
        std::string reason;
        if (!disc->Open(path, reason)) {
            emit(GameSourceEvent::DiscOpenFailed, path, reason);
            return false;
        }
        const auto* entry = disc->Find(image_name);
        if (!entry || entry->dir) {
            emit(GameSourceEvent::ImageMissing, path);
            return false;
        }
        auto image = XbeImageBytes::Allocate(entry->size);
        if (disc->Read(*entry, 0, image.data(), entry->size) != entry->size) {
            emit(GameSourceEvent::ImageMissing, path);
            return false;
        }
        return consider(directory, path, std::move(image), std::move(disc));
    };
    const auto inspect_directory = [&](const fs::path& directory) {
        XbeImageBytes extracted;
        if (ReadHostImage(directory / image_name, extracted) &&
            consider(directory, directory, std::move(extracted), nullptr)) return true;

        std::vector<fs::path> iso_images, xiso_images;
        std::error_code error;
        for (fs::directory_iterator it(directory, error), end; it != end; it.increment(error)) {
            const auto extension = DiscImageExtension(it->path());
            if (extension == DiscExtension::Other || !it->is_regular_file(error)) continue;
            auto& images = extension == DiscExtension::Iso ? iso_images : xiso_images;
            images.push_back(it->path());
        }
        // Preserve which image wins in folders that already contain .iso files.
        for (auto* images : {&iso_images, &xiso_images}) {
            std::sort(images->begin(), images->end());
            for (const auto& image : *images)
                if (inspect_disc(directory, image)) return true;
        }
        return false;
    };

    std::error_code error;
    if (override_path) {
        const auto& source = *override_path;
        if (source.is_absolute()) {
            if (fs::is_regular_file(source, error)) {
                inspect_disc(source.parent_path(), source);
                return selected;
            }
            if (fs::is_directory(source, error)) {
                inspect_directory(source);
                return selected;
            }
        }
        emit(GameSourceEvent::InvalidOverride, source);
        return {};
    }

    // Keep searching past empty directories and remember the nearest
    // different release for the confirmation dialog.
    auto directory = executable_directory;
    for (int depth = 0; depth < 6; ++depth) {
        const auto assets = directory / "assets";
        if (fs::is_directory(assets, error) && inspect_directory(assets)) break;
        auto parent = directory.parent_path();
        if (parent.empty() || parent == directory) break;
        directory = std::move(parent);
    }
    return selected;
}

}  // namespace temp_recomp::storage
