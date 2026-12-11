/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Moved from the project's bundled runtime/app/game_files.cpp.
// Win32 presentation policy for the shared game source selector.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdlib>
#include <utility>

#include "app.h"
#include "../core/log.h"
#include "image_symbols.h"
#include "../../storage/game_source.h"

extern const char kImageSha1[];      // exact XBE identity written by CMake
extern const char kImageDiscPath[];  // where the XBE is on the disc, written by CMake

namespace app {
namespace {

namespace fs = std::filesystem;
using temp_recomp::storage::GameSourceEvent;
using temp_recomp::storage::GameSourceMatch;

void ReportGameSource(GameSourceEvent event, const fs::path& source, std::string_view detail) {
    const auto source_utf8 = source.u8string();
    const auto* source_text = reinterpret_cast<const char*>(source_utf8.c_str());
    switch (event) {
        case GameSourceEvent::InvalidOverride:
            LOGE("game: TEMP_RECOMP_ASSETS must name an existing absolute directory or disc image");
            break;
        case GameSourceEvent::DiscOpenFailed:
            LOGW("game: %s: %.*s", source_text, static_cast<int>(detail.size()), detail.data());
            break;
        case GameSourceEvent::ImageMissing:
            LOGW("game: %s has no %s", source_text, kImageDiscPath);
            break;
        case GameSourceEvent::ExactImage:
        case GameSourceEvent::DifferentImage:
            LOGR("Game: %s in %s, sha1 %.*s%s", kImageDiscPath, source_text,
                 static_cast<int>(detail.size()), detail.data(),
                 event == GameSourceEvent::ExactImage ? "" : ", another release");
            break;
    }
}

}  // namespace

bool FindGame(GameFiles& game) {
    std::optional<fs::path> configured;
    if (const wchar_t* path = _wgetenv(L"TEMP_RECOMP_ASSETS")) configured.emplace(path);
    auto candidate = temp_recomp::storage::FindGameSource(
        configured ? fs::path{} : ExeDir(), configured, kImageDiscPath, kImageSha1, ReportGameSource);
    if (candidate.match == GameSourceMatch::Missing) {
        MessageBoxW(nullptr, kGame.missing, kGame.short_title, MB_ICONERROR);
        return false;
    }
    if (candidate.match == GameSourceMatch::DifferentRelease) {
        std::wstring text = candidate.source.filename().wstring() +
                            L" is a different release of the game than this build was made from, and will most likely "
                            L"crash.\n\nStart it anyway?";
        if (MessageBoxW(nullptr, text.c_str(), kGame.short_title, MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
            return false;
    }
    game = {std::move(candidate.directory), std::move(candidate.xbe)};
    kernel::MountDisc(std::move(candidate.disc));
    return true;
}

}  // namespace app
