#include "app/app.h"
#include "core/log.h"
#include "core/input.h"
#include "keyboard_win32.h"
#include <imgui.h>

namespace {
temp_recomp::Win32KeyboardPad<> keyboard;
bool KeyboardCaptured() {
    std::lock_guard lock(app::UiLock());
    return ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureKeyboard;
}
void KeyboardWindow(void* window) { keyboard.Bind(static_cast<HWND>(window)); }
bool KeyboardMessage(void* window, uint32_t message, uintptr_t key, intptr_t flags, intptr_t* result) {
    if (!keyboard.Message(static_cast<HWND>(window), message, key, flags, KeyboardCaptured())) return false;
    *result = 0;
    return true;
}
void KeyboardPoll(int port, input::Pad& pad) { keyboard.Merge(port, pad, KeyboardCaptured()); }
void Initialize() {
    auto& s = app::Get();
    s.display_mode = app::DisplayMode::Windowed;
    s.width = 640; s.height = 480; s.aspect_ratio = "auto";
    s.ultrawide = false; s.hdr = "off"; s.render_percent = 100;
    s.fps_cap = 60; s.vsync = false;
    LOGR("The Warriors: automatic temp-recomp integration; no game hooks");
    std::string error;
    if (!keyboard.Load(app::ExeDir() / L"keyboard.ini", error))
        LOGR("Native keyboard unavailable: %s", error.c_str());
    else LOGR("Native keyboard: %s, %u bindings; game-window events only",
              keyboard.Enabled() ? "enabled" : "disabled", keyboard.BindingCount());
}
}
const app::GameInfo app::kGame = {
    .title = L"The Warriors - Native", .short_title = L"The Warriors",
    .name = L"TheWarriorsNative", .log = "warriors-retail",
    .settings = "retail-settings.toml", .splash = L"",
    .missing = L"Set TEMP_RECOMP_ASSETS to the matching USA disc image.",
    .images = {{"default.xbe", "warriors_retail"}}, .options = {},
    .load = nullptr, .save = nullptr, .init = Initialize, .loaded = nullptr,
    .window = KeyboardWindow, .message = KeyboardMessage, .ui = nullptr,
    .pad = KeyboardPoll, .rumble = nullptr,
};
