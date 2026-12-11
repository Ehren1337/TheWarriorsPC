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
// Carried forward from the project's bundled runtime/core/diag.h.
#pragma once
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <filesystem>

// diagnostics switched on by environment variables, read once
namespace diag {

// XBE_PERF set: perf log lines once a second and the read-backs named
inline bool Perf() {
    static const bool on = std::getenv("XBE_PERF") != nullptr;
    return on;
}

// XBE_CAPTURE_DIR: where Insert saves a frame (and Esc pauses), empty: Insert does not capture
inline const std::filesystem::path& CaptureDir() {
    static const std::filesystem::path dir = [] {
#ifdef _WIN32
        const wchar_t* v = _wgetenv(L"XBE_CAPTURE_DIR");
#else
        const char* v = std::getenv("XBE_CAPTURE_DIR");
#endif
        return v ? std::filesystem::path(v) : std::filesystem::path();
    }();
    return dir;
}

// XBE_CAPTURE_PROBE "x,y": a point of the presented picture as fractions of its width and height. An Insert capture reads
// that pixel back after every clear and draw into the frame and lists the ones that changed it or whose triangles
// reach it; false when unset or not two fractions
inline bool CaptureProbe(float& x, float& y) {
    static const std::array<float, 2> at = [] {
        std::array<float, 2> none{-1, -1};
        const char* v = std::getenv("XBE_CAPTURE_PROBE");
        if (!v) return none;
        char* end = nullptr;
        float px = std::strtof(v, &end);
        if (end == v || *end != ',') return none;
        const char* ys = end + 1;
        float py = std::strtof(ys, &end);
        if (end == ys || !(px >= 0 && px <= 1 && py >= 0 && py <= 1)) return none;
        return std::array<float, 2>{px, py};
    }();
    x = at[0];
    y = at[1];
    return x >= 0;
}

// Posted by the renderer to the game window once an Insert capture is written: wParam is its folder name, HHMMSS as a
// number. WM_APP + 0x3f3; the window's own messages use WM_APP + 1 and + 2.
inline constexpr unsigned kCaptureSavedMessage = 0x8000u + 0x3f3u;

// Insert without XBE_CAPTURE_PROBE: where the mouse pointed in the window's client area at the key press, as fractions
// of its width and height. The window thread sets it before asking for the capture; the renderer reads it when the
// capture starts and maps it onto the picture. Outside the client area nothing is stored and nothing is probed.
inline std::atomic<uint64_t>& CapturePointerBits() {
    static std::atomic<uint64_t> bits{~0ull};
    return bits;
}
inline void SetCapturePointer(float x, float y) {
    const bool inside = x >= 0 && x <= 1 && y >= 0 && y <= 1;
    CapturePointerBits().store(inside ? uint64_t(std::bit_cast<uint32_t>(x)) | uint64_t(std::bit_cast<uint32_t>(y)) << 32
                                      : ~0ull,
                               std::memory_order_release);
}
inline bool CapturePointer(float& x, float& y) {
    const uint64_t bits = CapturePointerBits().load(std::memory_order_acquire);
    if (bits == ~0ull) return false;
    x = std::bit_cast<float>(uint32_t(bits));
    y = std::bit_cast<float>(uint32_t(bits >> 32));
    return true;
}

}  // namespace diag
