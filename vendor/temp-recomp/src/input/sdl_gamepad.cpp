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
// controllers through SDL: Xbox, PlayStation and Switch pads read into the console controller's report
#include "sdl_gamepad.h"
#include "scripted_pad.h"
#include <chrono>
#include <cstdlib>

#include <algorithm>
#include <iterator>
#include <mutex>

#include <SDL3/SDL.h>

#include "../runtime/core/log.h"

namespace input {

namespace {

// a controller takes the lowest free port when it is plugged in and keeps it until it is unplugged
std::mutex g_lock;
bool g_sdl = false;
ScriptedPad g_replay;
// Optional owned-test control only. Ordinary play never polls files or takes this lock.
std::mutex g_replay_lock;
std::filesystem::path g_replay_live_path;
std::filesystem::file_time_type g_replay_live_stamp{};
auto g_replay_checked = std::chrono::steady_clock::now();
auto g_replay_start = std::chrono::steady_clock::now();
SDL_Gamepad* g_pads[4] = {};

void AddPad(SDL_JoystickID id) {
    for (SDL_Gamepad* pad : g_pads)
        if (pad && SDL_GetGamepadID(pad) == id) return;
    SDL_Gamepad** slot = std::find(std::begin(g_pads), std::end(g_pads), nullptr);
    if (slot == std::end(g_pads)) return;
    *slot = SDL_OpenGamepad(id);
    const char* name = *slot ? SDL_GetGamepadName(*slot) : SDL_GetError();
    LOGI("input: controller %d %s: %s", int(slot - g_pads) + 1, *slot ? "plugged in" : "failed to open", name ? name : "");
}

void RemovePad(SDL_JoystickID id) {
    for (int i = 0; i < 4; i++) {
        if (!g_pads[i] || SDL_GetGamepadID(g_pads[i]) != id) continue;
        SDL_CloseGamepad(g_pads[i]);
        g_pads[i] = nullptr;
        LOGI("input: controller %d unplugged", i + 1);
    }
}

// once a millisecond at most, however many ports and threads read
void UpdatePads() {
    static uint64_t last = 0;
    uint64_t now = SDL_GetTicks();
    if (!g_sdl || now == last) return;
    last = now;
    // Guest threads also poll controllers. SDL_PumpEvents requires the main thread.
    SDL_UpdateGamepads();
    SDL_Event e;
    while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1) {
        if (e.type == SDL_EVENT_GAMEPAD_ADDED) AddPad(e.gdevice.which);
        else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) RemovePad(e.gdevice.which);
    }
}

}  // namespace

void Init() {
    if (const wchar_t* path = _wgetenv(L"TEMP_RECOMP_PAD_SCRIPT")) {
        g_replay.Load(path);
        const char* live = std::getenv("TEMP_RECOMP_PAD_LIVE");
        if (live && std::string(live) == "1") {
            g_replay_live_path = path;
            g_replay_live_stamp = std::filesystem::last_write_time(path);
            LOGR("input: explicit live owned-test replay enabled");
        }
        g_replay_start = std::chrono::steady_clock::now();
        LOGR("input: explicit development replay enabled for port 0");
    }
    // WGI reads the triggers apart and HIDAPI takes PlayStation and Switch pads. Reads come from the guest's threads,
    // so SDL's own thread takes the device notices.
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        LOGE("input: SDL failed to start, no controllers: %s", SDL_GetError());
        return;
    }
    int v = SDL_GetVersion();
    LOGI("input: SDL %d.%d.%d", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
    std::lock_guard lock(g_lock);
    g_sdl = true;
    int count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&count)) {
        for (int i = 0; i < count; i++) AddPad(ids[i]);
        SDL_free(ids);
    }
}

namespace host {

Pad Poll(int port, PadMapper map) {
    Pad p;
    {
        std::lock_guard lock(g_lock);
        UpdatePads();
        if (SDL_Gamepad* pad = port >= 0 && port < 4 ? g_pads[port] : nullptr) {
            p.connected = true;
            constexpr SDL_GamepadButton kButtons[] = {
                SDL_GAMEPAD_BUTTON_DPAD_UP,   SDL_GAMEPAD_BUTTON_DPAD_DOWN,  SDL_GAMEPAD_BUTTON_DPAD_LEFT,
                SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_START,     SDL_GAMEPAD_BUTTON_BACK,
                SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK};
            for (int i = 0; i < 8; i++) p.buttons |= uint16_t(SDL_GetGamepadButton(pad, kButtons[i]) << i);
            // A B X Y black white
            constexpr SDL_GamepadButton kAnalog[] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST,
                                                     SDL_GAMEPAD_BUTTON_WEST,  SDL_GAMEPAD_BUTTON_NORTH,
                                                     SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER};
            for (int i = 0; i < 6; i++) p.analog[i] = SDL_GetGamepadButton(pad, kAnalog[i]) ? 0xFF : 0;
            auto axis = [&](SDL_GamepadAxis a) { return int(SDL_GetGamepadAxis(pad, a)); };
            // 0 to 32767 into 0 to 255
            p.analog[6] = uint8_t(std::max(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), 0) >> 7);
            p.analog[7] = uint8_t(std::max(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), 0) >> 7);
            // SDL's sticks have y down
            // not plain negation: -32768 has no positive
            p.lx = int16_t(axis(SDL_GAMEPAD_AXIS_LEFTX));
            p.ly = int16_t(-1 - axis(SDL_GAMEPAD_AXIS_LEFTY));
            p.rx = int16_t(axis(SDL_GAMEPAD_AXIS_RIGHTX));
            p.ry = int16_t(-1 - axis(SDL_GAMEPAD_AXIS_RIGHTY));
        }
    }
    if (!g_replay_live_path.empty()) {
        std::lock_guard replay_lock(g_replay_lock);
        const auto now = std::chrono::steady_clock::now();
        if (now - g_replay_checked >= std::chrono::milliseconds(50)) {
            g_replay_checked = now;
            std::error_code error;
            const auto stamp = std::filesystem::last_write_time(g_replay_live_path, error);
            if (!error && stamp != g_replay_live_stamp) {
                try { g_replay.Load(g_replay_live_path); }
                catch (const std::exception& e) { LOGR("input: rejected live replay: %s", e.what()); }
                g_replay_live_stamp = stamp;
            }
        }
        g_replay.Apply(port, std::chrono::duration<double>(now - g_replay_start).count(), p);
    } else if (g_replay.Enabled() && port == 0) {
        g_replay.Apply(port, std::chrono::duration<double>(std::chrono::steady_clock::now() - g_replay_start).count(), p);
    }
    if (map) map(port, p);
    return p;
}

PadStyle Style(int port) {
    if (g_replay.Enabled() && port == 0) {
        // Owned test runs have no real controller; this names the one whose markings to show.
        static const PadStyle replay = [] {
            const char* value = std::getenv("TEMP_RECOMP_PAD_SCRIPT_STYLE");
            const std::string name = value ? value : "";
            return name == "xbox360" ? PadStyle::Xbox360 : name == "xbox" ? PadStyle::Xbox : name == "ps3" ? PadStyle::PS3
                : name == "playstation" ? PadStyle::PlayStation : name == "nintendo" ? PadStyle::Nintendo : PadStyle::Unknown;
        }();
        return replay;
    }
    std::lock_guard lock(g_lock);
    SDL_Gamepad* pad = port >= 0 && port < 4 ? g_pads[port] : nullptr;
    switch (pad ? SDL_GetGamepadType(pad) : SDL_GAMEPAD_TYPE_UNKNOWN) {
    case SDL_GAMEPAD_TYPE_XBOX360: return PadStyle::Xbox360;
    case SDL_GAMEPAD_TYPE_XBOXONE: return PadStyle::Xbox;  // and Series
    case SDL_GAMEPAD_TYPE_PS3: return PadStyle::PS3;
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5: return PadStyle::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return PadStyle::Nintendo;
    default: return PadStyle::Unknown;
    }
}

// the motors run until set again
void Rumble(int port, uint16_t left, uint16_t right, RumbleMapper map) {
    if (map) map(port, left, right);
    std::lock_guard lock(g_lock);
    if (port >= 0 && port < 4 && g_pads[port]) SDL_RumbleGamepad(g_pads[port], left, right, 0);
}

}  // namespace host

}  // namespace input
