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
#pragma once
#include <cstdint>

namespace input {

// the console controller's report, analog buttons are 0-255
struct Pad {
    bool connected = false;
    uint16_t buttons = 0;  // dpad up/down/left/right, start, back, left thumb, right thumb
    uint8_t analog[8] = {};  // A B X Y black white left trigger right trigger
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    // Padding is not controller state and must not advance an Xbox packet.
    bool operator==(const Pad&) const = default;
};

// How the controller's buttons are marked. Unknown: none, a generic one, or one with another button layout.
enum class PadStyle : uint8_t { Unknown, Xbox360, Xbox, PS3, PlayStation, Nintendo };

// Call on the window thread before guest execution.
void Init();

namespace host {
using PadMapper = void (*)(int port, Pad& pad);
using RumbleMapper = void (*)(int port, uint16_t& left, uint16_t& right);

// Optional callbacks apply after polling and before sending a rumble command,
// respectively. Callbacks run outside the SDL device lock.
Pad Poll(int port, PadMapper map = nullptr);
PadStyle Style(int port);
void Rumble(int port, uint16_t left, uint16_t right, RumbleMapper map = nullptr);
}  // namespace host

}  // namespace input
