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
// Moved from the project's bundled runtime/app/settings.cpp.
// the settings file beside the exe
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

#include <toml++/toml.hpp>

#include "app.h"
#include "../core/log.h"
#include "../../render/display_shape.h"

namespace app {

namespace {

const char* kModes[] = {"fullscreen", "borderless", "windowed"};

// the aspects a setting can name; auto is first and takes the output's own
struct NamedAspect {
    const char* key;
    float aspect;
};
const NamedAspect kAspects[] = {{"auto", 0.0f},           {"4:3", 4.0f / 3.0f},   {"16:9", 16.0f / 9.0f},
                                {"16:10", 16.0f / 10.0f}, {"21:9", 21.0f / 9.0f}, {"32:9", 32.0f / 9.0f}};

const char* kHdrModes[] = {"off", "auto", "on"};  // HdrMode's order

// the chosen entry's index, auto for a name this build does not know
uint32_t ChosenAspect() {
    const std::string& key = Get().aspect_ratio;
    for (uint32_t i = 1; i < std::size(kAspects); i++)
        if (key == kAspects[i].key) return i;
    return 0;
}

std::filesystem::path File() { return ExeDir() / kGame.settings; }

}  // namespace

Settings& Get() {
    static Settings s;
    return s;
}

void Load() {
    Settings& s = Get();
    if (kGame.default_settings) s = *kGame.default_settings;
    toml::table t;
    try {
        t = toml::parse_file(File().string());
    } catch (...) {
        return;
    }
    std::string mode = t["display_mode"].value_or(std::string(kModes[uint32_t(s.display_mode)]));
    for (uint32_t i = 0; i < 3; i++)
        if (mode == kModes[i]) s.display_mode = DisplayMode(i);
    s.width = t["width"].value_or(s.width);
    s.height = t["height"].value_or(s.height);
    s.render_percent = t["render_percent"].value_or(s.render_percent);
    s.render_scale = t["render_scale"].value_or(s.render_scale);
    s.fps_cap = t["fps_cap"].value_or(s.fps_cap);
    s.vsync = t["vsync"].value_or(s.vsync);
    s.aniso = t["anisotropic_filtering"].value_or(s.aniso);
    std::string aspect = t["aspect_ratio"].value_or(s.aspect_ratio);
    for (const NamedAspect& a : kAspects)
        if (aspect == a.key) s.aspect_ratio = aspect;
    s.ultrawide = t["ultrawide"].value_or(s.ultrawide);
    s.join_ip = t["join_ip"].value_or(s.join_ip);
    // a file from before HDR has none of these: off, and the rest as they default
    std::string hdr = t["hdr"].value_or(s.hdr);
    for (const char* m : kHdrModes)
        if (hdr == m) s.hdr = hdr;
    s.hdr_paper_white = t["hdr_paper_white"].value_or(s.hdr_paper_white);
    s.hdr_peak = t["hdr_peak"].value_or(s.hdr_peak);
    s.xbox_blur = t["xbox_blur"].value_or(s.xbox_blur);
    s.start_notice_seconds = t["start_notice_seconds"].value_or(s.start_notice_seconds);
    for (const Option& o : kGame.options) {
        if (o.flag) *o.flag = t[o.key].value_or(*o.flag);
        else *o.value = t[o.key].value_or(*o.value);
    }
    if (kGame.load) kGame.load(&t);
}

namespace {

toml::table Table() {
    const Settings& s = Get();
    toml::table t{{"display_mode", kModes[uint32_t(s.display_mode)]},
                  {"width", int64_t(s.width)},
                  {"height", int64_t(s.height)},
                  {"render_percent", int64_t(s.render_percent)},
                  {"render_scale", int64_t(s.render_scale)},
                  {"fps_cap", int64_t(s.fps_cap)},
                  {"vsync", s.vsync},
                  {"anisotropic_filtering", int64_t(s.aniso)},
                  {"aspect_ratio", s.aspect_ratio},
                  {"ultrawide", s.ultrawide},
                  {"join_ip", s.join_ip},
                  {"hdr", s.hdr},
                  {"hdr_paper_white", int64_t(s.hdr_paper_white)},
                  {"hdr_peak", int64_t(s.hdr_peak)},
                  {"xbox_blur", s.xbox_blur},
                  {"start_notice_seconds", int64_t(s.start_notice_seconds)}};
    for (const Option& o : kGame.options) {
        if (o.flag) t.insert(o.key, *o.flag);
        else t.insert(o.key, int64_t(*o.value));
    }
    if (kGame.save) kGame.save(&t);
    return t;
}

}  // namespace

void Save() {
    std::ofstream f(File());
    f << Table() << "\n";
}

void LogSettings() {
    std::ostringstream text;
    text << Table();
    std::istringstream lines(text.str());
    LOGR("Settings:");
    for (std::string line; std::getline(lines, line);)
        if (!line.empty()) LOGR("  %s", line.c_str());
}

Mode Desktop() {
    HMONITOR mon = MonitorFromWindow(static_cast<HWND>(Window()), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &dm))
        return {dm.dmPelsWidth, dm.dmPelsHeight};
    return {uint32_t(GetSystemMetrics(SM_CXSCREEN)), uint32_t(GetSystemMetrics(SM_CYSCREEN))};
}

Mode Output() {
    const Settings& s = Get();
    if (s.width && s.height) return {s.width, s.height};
    return Desktop();
}

namespace {

// asked per frame, per viewport change and per fold push: the desktop mode lookup only runs when an input changes
temp_recomp::DisplayShape Shaped() {
    static temp_recomp::DisplayShapeCache shape;
    const Settings& s = Get();
    const uint32_t width = s.width, height = s.height;
    const uint64_t mode = uint64_t(width) << 32 | height;
    const uint32_t choice = ChosenAspect();
    const bool ultrawide = s.ultrawide;
    const uint32_t pick = choice << 1 | uint32_t(ultrawide);
    return shape.Get(mode, pick, [=] {
        const Mode output = width && height ? Mode{width, height} : Desktop();
        return temp_recomp::ComputeDisplayShape(output.width, output.height, kAspects[choice].aspect, ultrawide);
    });
}

}  // namespace

bool Widescreen() { return Shaped().wide; }

float AspectWiden() { return Shaped().widen; }

float TargetAspect() { return Shaped().target; }

namespace {

std::atomic<uint32_t> g_guest_height{480};  // as the renderer last asked, for the menu's text

float AutoRenderScale(uint32_t guest_height) {
    float h = Output().height * (Get().render_percent / 100.0f);
    return guest_height ? std::max(h / guest_height, 0.1f) : 1.0f;
}

}  // namespace

float RenderScale(uint32_t guest_height) {
    if (guest_height) g_guest_height.store(guest_height, std::memory_order_relaxed);
    if (const uint32_t percent = Get().render_scale) return std::clamp(percent, 25u, 800u) / 100.0f;
    return AutoRenderScale(guest_height);
}

void RenderScaleRefused(float kept) {
    const uint32_t percent = uint32_t(std::lround(kept * 100.0f));
    LOGE("render scale %.2f refused by the GPU, staying at %.2f", RenderScale(g_guest_height.load()), kept);
    Get().render_scale = std::fabs(AutoRenderScale(g_guest_height.load()) - kept) < 1e-3f ? 0 : std::clamp(percent, 25u, 800u);
    Save();  // else the next start would ask for it again
}

std::string RenderScaleText() {
    const auto text = [](float scale) {
        char number[16];
        std::snprintf(number, sizeof(number), "%.4gx", std::round(scale * 100.0f) / 100.0f);
        return std::string(number);
    };
    const float scale = RenderScale(g_guest_height.load(std::memory_order_relaxed));
    return Get().render_scale ? text(scale) : "Auto (" + text(scale) + ")";
}

HdrMode HdrWanted() {
    const std::string& m = Get().hdr;
    for (uint32_t i = 1; i < std::size(kHdrModes); i++)
        if (m == kHdrModes[i]) return HdrMode(i);
    return HdrMode::Off;
}

// Windows shows SDR content in HDR at 80 to 480 nits; below 80 the game would be dimmer than scRGB's own white
uint32_t PaperWhiteNits() { return std::clamp(Get().hdr_paper_white, 80u, 480u); }

// 10000 nits is where PQ, the signal an HDR display is sent, ends
uint32_t PeakNits() {
    uint32_t p = Get().hdr_peak;
    return p ? std::clamp(p, 80u, 10000u) : 0;
}

namespace {

std::mutex g_hdr_lock;  // the renderer sets the status, the UI reads it
HdrStatus g_hdr{false, false, 0, "the display was not looked at yet"};

}  // namespace

HdrStatus Hdr() {
    std::lock_guard lock(g_hdr_lock);
    return g_hdr;
}

void SetHdr(const HdrStatus& s) {
    std::lock_guard lock(g_hdr_lock);
    g_hdr = s;
}

}  // namespace app
