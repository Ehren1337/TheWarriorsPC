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
// Explicit, bounded controller replay for owned development runs. No OS input.
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "sdl_gamepad.h"

namespace input {
class ScriptedPad {
    struct Press { double at, duration; Pad value; };
    std::vector<Press> presses_;
    bool enabled_ = false;
    static void Buttons(const std::string& text, Pad& p) {
        std::istringstream parts(text);
        std::string b;
        while (std::getline(parts, b, '+')) {
            if (b == "UP") p.buttons |= 1;
            else if (b == "DOWN") p.buttons |= 2;
            else if (b == "LEFT") p.buttons |= 4;
            else if (b == "RIGHT") p.buttons |= 8;
            else if (b == "START") p.buttons |= 16;
            else if (b == "BACK") p.buttons |= 32;
            else if (b == "LCLICK") p.buttons |= 64;
            else if (b == "RCLICK") p.buttons |= 128;
            else if (b == "A") p.analog[0] = 255;
            else if (b == "B") p.analog[1] = 255;
            else if (b == "X") p.analog[2] = 255;
            else if (b == "Y") p.analog[3] = 255;
            else if (b == "BLACK") p.analog[4] = 255;
            else if (b == "WHITE") p.analog[5] = 255;
            else if (b == "LT") p.analog[6] = 255;
            else if (b == "RT") p.analog[7] = 255;
            else if (b == "LSUP") p.ly = 32767;
            else if (b == "LSDOWN") p.ly = -32767;
            else if (b == "LSLEFT") p.lx = -32767;
            else if (b == "LSRIGHT") p.lx = 32767;
            else if (b == "RSUP") p.ry = 32767;
            else if (b == "RSDOWN") p.ry = -32767;
            else if (b == "RSLEFT") p.rx = -32767;
            else if (b == "RSRIGHT") p.rx = 32767;
            else throw std::runtime_error("Unknown scripted pad button: " + b);
        }
        if (text.empty() || text.back() == '+') throw std::runtime_error("Empty scripted pad button");
    }
public:
    // Rows: seconds-after-input-init, held-seconds, button[+button]. Comments use #.
    void Load(const std::filesystem::path& path) {
        if (!path.is_absolute() || std::filesystem::file_size(path) > 8192)
            throw std::runtime_error("Pad replay needs an absolute file of at most 8192 bytes");
        std::ifstream file(path);
        if (!file) throw std::runtime_error("Cannot read pad replay");
        std::vector<Press> parsed;
        std::string line;
        while (std::getline(file, line)) {
            line = line.substr(0, line.find('#'));
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
            Press press{};
            std::string buttons, extra;
            std::istringstream row(line);
            if (!(row >> press.at >> press.duration >> buttons) || (row >> extra) ||
                !std::isfinite(press.at) || !std::isfinite(press.duration) || press.at < 0 ||
                press.at > 3600 || press.duration <= 0 || press.duration > 2 || parsed.size() >= 64)
                throw std::runtime_error("Invalid pad replay row or more than 64 events");
            Buttons(buttons, press.value);
            parsed.push_back(press);
        }
        if (file.bad()) throw std::runtime_error("Pad replay read failed");
        presses_ = std::move(parsed);
        enabled_ = true;
    }
    bool Enabled() const { return enabled_; }
    void Apply(int port, double seconds, Pad& pad) const {
        if (!enabled_ || port != 0) return;
        pad = {};
        pad.connected = true;
        for (const Press& press : presses_) {
            if (!(seconds >= press.at && seconds < press.at + press.duration)) continue;
            pad.buttons |= press.value.buttons;
            for (int i = 0; i < 8; ++i) pad.analog[i] |= press.value.analog[i];
            if (press.value.lx) pad.lx = press.value.lx;
            if (press.value.ly) pad.ly = press.value.ly;
            if (press.value.rx) pad.rx = press.value.rx;
            if (press.value.ry) pad.ry = press.value.ry;
        }
    }
};
} // namespace input
