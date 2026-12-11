// Adapted from XboxXBERecomp runtime/app/game_files.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/licenses/XboxXBERecomp/LICENSE for the accompanying notice.
#pragma once

#include "disc.h"
#include "xbe_image_bytes.h"

#include <optional>

namespace temp_recomp::storage {

enum class GameSourceMatch { Missing, Exact, DifferentRelease };
enum class GameSourceEvent { InvalidOverride, DiscOpenFailed, ImageMissing, ExactImage, DifferentImage };

using GameSourceReport = void (*)(GameSourceEvent, const std::filesystem::path&, std::string_view detail);

struct GameSource {
    GameSourceMatch match = GameSourceMatch::Missing;
    std::filesystem::path directory;
    std::filesystem::path source;
    XbeImageBytes xbe;
    std::unique_ptr<kernel::Disc> disc;
};

// Returns the first exact XBE, or the first alternative for the caller to
// present as a different release. This does not publish the disc mount.
GameSource FindGameSource(const std::filesystem::path& executable_directory,
                          const std::optional<std::filesystem::path>& override_path,
                          std::string_view image_name, std::string_view expected_sha1,
                          GameSourceReport report = nullptr);

}  // namespace temp_recomp::storage
