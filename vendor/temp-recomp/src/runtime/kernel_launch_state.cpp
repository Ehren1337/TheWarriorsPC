// Adapted from XboxXBERecomp runtime/kernel/boot.cpp (MIT, Copyright (c) 2026 TGP482).
// See vendor/licenses/XboxXBERecomp/LICENSE for the accompanying notice.
#include "kernel_launch_state.h"

#include "core/host_memory_writes.h"
#include "core/log.h"
#include "guest_kernel_memory.h"
#include "guest_memory.h"
#include "kernel_boot_data.h"
#include "kernel_display_state.h"
#include "../storage/persisted_display.h"
#include "../storage/persisted_launch_page.h"
#ifdef _WIN32
#include "windows_relaunch.h"
#endif

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <utility>
#include <vector>

namespace kernel {

std::string g_launch_file;

namespace {
bool g_mark = false, g_kept_marked = false;
std::string g_picture, g_kept_picture;  // the last picture the title showed, raw path string with its terminator

std::string PersistFile() { return g_launch_file.substr(0, g_launch_file.find_last_of("/\\") + 1) + "display.bin"; }

// surface header (Common, Data, Lock, Format, Size) then the pixels at +0x40, as the XDK lays out its persisted copy
void LoadPersistedDisplay() {
    std::ifstream f(PersistFile(), std::ios::binary);
    auto display = temp_recomp::LoadPersistedDisplayRecord(f,
        [](uint32_t bytes) { return mem::AllocContiguous(0x40 + bytes, 0, 0xFFFFFFFF, 0x1000); },
        [](std::istream& input, uint32_t block, uint32_t bytes) {
            auto* pixels = static_cast<char*>(HostPtr(block + 0x40));
            auto host_write = temp_recomp::AdmitHostWrite(pixels, bytes);
            return bool(input.read(pixels, bytes));
        }, mem::FreeContiguous);
    if (!display) return;
    const auto block = display->block;
    W32(block, (display->common & 0xFFFF0000) | 1);
    W32(block + 4, mem::PhysicalFromVirtual(block + 0x40));
    W32(block + 8, 0);
    W32(block + 0xC, display->format);
    W32(block + 0x10, display->size);
    g_kept_picture = std::move(display->picture);
    g_kept_marked = display->marked;
    SetSavedDataAddress(block);
    LOGI("boot: display kept from the previous run, %u bytes%s", display->pixel_bytes, g_kept_marked ? ", marked" : "");
}
bool RestoreLaunchDataPage() {
    using Status = temp_recomp::LaunchPageLoadStatus;
    auto allocate = [](uint32_t bytes) { return mem::AllocContiguous(bytes, 0, UINT32_MAX, mem::kPage); };
    auto store = [](uint32_t address, std::span<const uint8_t> bytes) {
        auto* destination = HostPtr(address);
        auto host_write = temp_recomp::AdmitHostWrite(destination, bytes.size());
        std::memcpy(destination, bytes.data(), bytes.size());
    };
    auto publish = [](uint32_t address) {
        W32(g_launch_data_page_va, address);
        LOGI("boot: launch data from the previous run, type %u", R32(address));
        LoadPersistedDisplay();
        return true;
    };
#ifdef _WIN32
    std::array<uint8_t, temp_recomp::LaunchPageBytes> inherited;
    using Inherited = temp_recomp::InheritedLaunchPage;
    switch (temp_recomp::ReadInheritedLaunchPage(inherited)) {
        case Inherited::Invalid:
            LOGE("boot: could not read inherited launch data");
            return false;
        case Inherited::Read: {
            const auto page = temp_recomp::InstallLaunchPage(inherited, allocate, store, mem::FreeContiguous);
            if (page.status == Status::OutOfMemory) {
                LOGE("boot: could not allocate the guest launch data page");
                return false;
            }
            return publish(page.address);
        }
        case Inherited::Absent:
            break;
    }
#endif
    std::unique_ptr<std::FILE, decltype(&std::fclose)> file(std::fopen(g_launch_file.c_str(), "rb"), std::fclose);
    if (!file) {
        if (errno == ENOENT) return true;
        LOGE("boot: could not open launch data in %s", g_launch_file.c_str());
        return false;
    }
    const auto page = temp_recomp::LoadPersistedLaunchPage(file.get(), allocate, store, mem::FreeContiguous);
    switch (page.status) {
        case Status::Incomplete:
            LOGR("boot: incomplete launch data in %s; starting without a launch page", g_launch_file.c_str());
            return true;
        case Status::ReadFailed:
            LOGE("boot: read failed for launch data in %s", g_launch_file.c_str());
            return false;
        case Status::OutOfMemory:
            LOGE("boot: could not allocate the guest launch data page");
            return false;
        case Status::Loaded:
            file.reset();
            if (std::remove(g_launch_file.c_str()) != 0) {
                mem::FreeContiguous(page.address);
                LOGE("boot: could not consume launch data in %s", g_launch_file.c_str());
                return false;
            }
            return publish(page.address);
    }
    return false;
}

}  // namespace

bool RestoreGuestLaunchState(const std::string& data_directory) {
    g_launch_file = data_directory + "/launch.bin";
    if (!RestoreLaunchDataPage()) return false;
    std::remove(PersistFile().c_str());
    return true;
}

// Titles call PersistDisplay more than once (DOAX at every screen change), so the copy stays in memory and reaches
// the disk only when a quick reboot happens (WritePersistedDisplay). The buffer is reused while the size holds.
namespace {
std::vector<char> g_display;
}

void SavePersistedDisplay(uint32_t common, uint32_t format, uint32_t size, const void* pixels, uint32_t bytes) {
    const uint32_t head[7] = {temp_recomp::PersistedDisplayMagic, common, format, size, bytes, g_mark, uint32_t(g_picture.size())};
    g_display.resize(sizeof head + bytes + g_picture.size());
    std::memcpy(g_display.data(), head, sizeof head);
    std::memcpy(g_display.data() + sizeof head, pixels, bytes);
    std::memcpy(g_display.data() + sizeof head + bytes, g_picture.data(), g_picture.size());
}

void WritePersistedDisplay() {
    if (g_display.empty()) return;
    if (FILE* f = std::fopen(PersistFile().c_str(), "wb")) {
        std::fwrite(g_display.data(), 1, g_display.size(), f);
        std::fclose(f);
    }
}

void MarkPersistedDisplay() { g_mark = true; }
bool KeptDisplayMarked() { return g_kept_marked; }
void SetShownPicture(std::string path) { g_picture = std::move(path); }
const std::string& KeptPicture() { return g_kept_picture; }

}  // namespace kernel
