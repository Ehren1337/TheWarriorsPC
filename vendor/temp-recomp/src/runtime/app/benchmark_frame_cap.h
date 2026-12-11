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
// Moved from the project's bundled runtime/app/benchmark_frame_cap.h.
// Private process-only host pacing control. Never writes persisted settings or guest clocks.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace app {
inline uint32_t BenchmarkNumber(std::wstring_view text, uint32_t maximum) {
    if (text.empty()) throw std::invalid_argument("missing benchmark argument");
    uint32_t value = 0;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9' || value > (maximum - uint32_t(c - L'0')) / 10)
            throw std::invalid_argument("benchmark argument out of range");
        value = value * 10 + uint32_t(c - L'0');
        if (value > maximum) throw std::invalid_argument("benchmark argument out of range");
    }
    return value;
}
inline std::optional<uint32_t> ParseBenchmarkFrameCap(
        std::span<const std::wstring_view> arguments, int effective_instance) {
    std::optional<uint32_t> cap;
    for (size_t i = 1; i < arguments.size(); ++i) {
        if (arguments[i] != L"--benchmark-fps-cap") continue;
        if (cap || i + 1 == arguments.size())
            throw std::invalid_argument("--benchmark-fps-cap needs one value, 0..1000");
        cap = BenchmarkNumber(arguments[++i], 1000);
    }
    if (!cap) return std::nullopt;
    std::optional<uint32_t> instance;
    for (size_t i = 1; i < arguments.size(); ++i) {
        if (arguments[i] != L"--instance") continue;
        if (instance || i + 1 == arguments.size())
            throw std::invalid_argument("benchmark needs one explicit private --instance 2..8");
        instance = BenchmarkNumber(arguments[++i], 8);
    }
    if (!instance || *instance < 2 || int(*instance) != effective_instance)
        throw std::invalid_argument("benchmark needs a matching private --instance 2..8");
    return cap;
}
inline uint32_t EffectiveFrameCap(uint32_t setting, std::optional<uint32_t> benchmark) {
    return benchmark.value_or(setting);
}
// The settings file's cap, held to the rates the title keeps its speed at (GameInfo::frame_rates)
inline uint32_t TitleFrameCap(uint32_t setting, std::span<const uint32_t> rates) {
    uint32_t highest = 0;
    for (const uint32_t rate : rates) {
        if (!rate) return setting;
        if (rate > highest) highest = rate;
    }
    return !highest || (setting && setting < highest) ? setting : highest;
}
} // namespace app
