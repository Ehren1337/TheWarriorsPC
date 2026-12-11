// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/licenses/XboxXBERecomp/LICENSE for the accompanying notice.
#pragma once

#include <cstdint>
#include <string>

namespace kernel {

extern std::string g_launch_file;

// Called before the guest entry thread starts, after the drive mount creates
// the data directory. Publish only complete launch pages and display surfaces.
bool RestoreGuestLaunchState(const std::string& data_directory);
void SavePersistedDisplay(uint32_t common, uint32_t format, uint32_t size, const void* pixels, uint32_t bytes);
// writes the last kept display beside launch.bin for the next instance; only a quick reboot calls it
void WritePersistedDisplay();
void MarkPersistedDisplay();
bool KeptDisplayMarked();
void SetShownPicture(std::string path);
const std::string& KeptPicture();

}  // namespace kernel
