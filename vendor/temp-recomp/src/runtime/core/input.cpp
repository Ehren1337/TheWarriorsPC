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
// Moved from the project's bundled runtime/core/input.cpp.
#include "input.h"
#include "diag.h"
#include "../app/app.h"
#include "../frame_pause.h"
#include "../pause_menu.h"

#include <mutex>
#include <optional>

namespace input {

namespace {
std::mutex g_pause_lock;  // the game and the port poller both poll
temp_recomp::PausePad g_pause_pads[4];
bool g_connected[4] = {};

// Names the first connected controller for the notice at the start, when one comes or goes.
void NoteConnected(int port, bool connected) {
    int first = -1;
    {
        std::lock_guard lock(g_pause_lock);
        if (g_connected[port] == connected) return;
        g_connected[port] = connected;
        for (int i = 3; i >= 0; --i)
            if (g_connected[i]) first = i;
    }
    temp_recomp::TitlePauseMenu().Connected(first < 0 ? std::nullopt : std::optional(host::Style(first)));
}
}  // namespace

// Capture runs: White and Black hide Start, which then pauses; a paused game sees nothing pressed. The game's own
// mapping can add keyboard keys to the controller, so the controller alone tells which of them the player uses.
Pad Poll(int port) {
    if (diag::CaptureDir().empty() || port < 0 || port > 3) return host::Poll(port, app::kGame.pad);
    const Pad controller = host::Poll(port);
    NoteConnected(port, controller.connected);
    Pad pad = controller;
    if (app::kGame.pad) app::kGame.pad(port, pad);
    if (temp_recomp::FramePause::Paused()) {
        Pad quiet;
        quiet.connected = pad.connected;
        return quiet;
    }
    temp_recomp::PauseAction action;
    {
        std::lock_guard lock(g_pause_lock);
        action = g_pause_pads[port].Play(pad);
    }
    if (action != temp_recomp::PauseAction::None) {
        auto& menu = temp_recomp::TitlePauseMenu();
        if (temp_recomp::PausePad::Pressed(controller) & temp_recomp::PausePad::kStart) menu.UsePad(host::Style(port));
        else menu.UseKeyboard();
        app::PausePress(action);
    }
    return pad;
}

void PollPaused(float seconds) {
    for (int port = 0; port < 4; ++port) {
        const Pad controller = host::Poll(port);
        if (temp_recomp::PausePad::InUse(controller)) temp_recomp::TitlePauseMenu().UsePad(host::Style(port));
        Pad pad = controller;
        if (app::kGame.pad) app::kGame.pad(port, pad);
        temp_recomp::PauseAction action;
        {
            std::lock_guard lock(g_pause_lock);
            action = g_pause_pads[port].Paused(pad);
        }
        if (action != temp_recomp::PauseAction::None) app::PausePress(action);
        temp_recomp::TitlePauseMenu().Steer(pad, seconds);
    }
}

void Rumble(int port, uint16_t left, uint16_t right) {
    host::Rumble(port, left, right, app::kGame.rumble);
}

}  // namespace input
