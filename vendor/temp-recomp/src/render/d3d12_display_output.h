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
// Output selection and tone mapping from the project's bundled renderer.
#pragma once

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace temp_recomp {

inline bool D3D12OutputUsesPq(DXGI_COLOR_SPACE_TYPE color) noexcept {
    return color == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ||
           color == DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020;
}

inline const char* D3D12OutputColorName(DXGI_COLOR_SPACE_TYPE color) noexcept {
    switch (color) {
    case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709: return "sRGB, SDR";
    case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020: return "PQ BT.2020, HDR";
    case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020: return "PQ BT.2020 studio range, HDR";
    default: return "other";
    }
}

class D3D12DisplayOutput {
    Microsoft::WRL::ComPtr<IDXGIFactory1> replacement_;
    Microsoft::WRL::ComPtr<IDXGIFactory1> observed_;
    DXGI_OUTPUT_DESC1 description_{};
    HMONITOR monitor_ = nullptr;
    bool was_current_ = false;
    bool known_ = false;

    static Microsoft::WRL::ComPtr<IDXGIOutput> FindOutput(IDXGIFactory1& factory,
                                                          HMONITOR monitor) noexcept {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; SUCCEEDED(factory.EnumAdapters1(i, adapter.ReleaseAndGetAddressOf())); ++i) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            for (UINT j = 0; SUCCEEDED(adapter->EnumOutputs(j, output.ReleaseAndGetAddressOf())); ++j) {
                DXGI_OUTPUT_DESC description{};
                if (SUCCEEDED(output->GetDesc(&description)) && description.Monitor == monitor)
                    return output;
            }
        }
        return nullptr;
    }

    IDXGIFactory1& CurrentFactory(IDXGIFactory1& initial) noexcept {
        if (initial.IsCurrent()) return initial;
        if (!replacement_ || !replacement_->IsCurrent()) {
            replacement_.Reset();
            CreateDXGIFactory2(0, IID_PPV_ARGS(&replacement_));
        }
        return replacement_ ? *replacement_.Get() : initial;
    }

public:
    // Refresh descriptions without recreating the swap chain when DXGI's
    // original factory becomes stale. Fresh snapshots own their factory.
    bool Refresh(HWND window, IDXGIFactory1& initial, IDXGISwapChain3& swap) noexcept {
        monitor_ = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        observed_ = &CurrentFactory(initial);
        was_current_ = observed_->IsCurrent();
        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        if (observed_.Get() == &initial) swap.GetContainingOutput(&output);
        if (!output) output = FindOutput(*observed_.Get(), monitor_);
        Microsoft::WRL::ComPtr<IDXGIOutput6> advanced;
        known_ = output && SUCCEEDED(output.As(&advanced)) && SUCCEEDED(advanced->GetDesc1(&description_));
        if (!known_) description_ = {};
        return known_;
    }

    bool Changed(HWND window) const noexcept {
        if (MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) != monitor_) return true;
        return was_current_ && !observed_->IsCurrent();
    }

    const DXGI_OUTPUT_DESC1& Description() const noexcept { return description_; }
    bool UsesPq() const noexcept { return known_ && D3D12OutputUsesPq(description_.ColorSpace); }
};

inline float D3D12HdrEffectivePeak(uint32_t setting, float display_peak) noexcept {
    return setting ? float(setting) : display_peak;
}

inline void FormatD3D12HdrMapping(char* out, std::size_t capacity, uint32_t white,
                                  uint32_t setting, float display_peak) {
    const float peak = D3D12HdrEffectivePeak(setting, display_peak);
    const char* roll = peak > 0 && float(white) > peak ? ", the top of the range rolled off into it" : "";
    if (setting) {
        std::snprintf(out, capacity, "game white %u nits, peak %u nits (hdr_peak)%s", white, setting, roll);
    } else if (peak > 0) {
        std::snprintf(out, capacity, "game white %u nits, peak %.1f nits (the display's)%s", white, peak, roll);
    } else {
        std::snprintf(out, capacity, "game white %u nits, no peak (the display reports none)", white);
    }
}

class D3D12HdrToneMapping {
    std::array<float,8> constants_{};
    uint32_t white_ = 0;
    float peak_ = 0;
    bool sdr_ = false;
    bool valid_ = false;

    // SMPTE ST 2084, matching the fullscreen shader.
    static float Pq(float nits) {
        constexpr float m1 = 2610.0f / 16384, m2 = 2523.0f / 4096 * 128;
        constexpr float c1 = 3424.0f / 4096, c2 = 2413.0f / 4096 * 32, c3 = 2392.0f / 4096 * 32;
        float y = std::pow(nits / 10000, m1);
        return std::pow((c1 + c2 * y) / (1 + c3 * y), m2);
    }

public:
    const std::array<float,8>& Constants(bool display_is_sdr, uint32_t white, uint32_t peak_setting,
                                        float display_peak) {
        const float peak = D3D12HdrEffectivePeak(peak_setting, display_peak);
        if (valid_ && sdr_ == display_is_sdr && (display_is_sdr || (white_ == white && peak_ == peak)))
            return constants_;

        constants_ = {1, 0, 2, 0, 0, 0, 0, 0};
        if (!display_is_sdr) {
            constants_[0] = float(white) / 80.0f;  // scRGB 1.0 = 80 nits
            constants_[1] = 1;
            if (peak > 0 && float(white) > peak) {
                float pw = Pq(float(white));
                float end = Pq(peak) / pw;
                constants_[2] = std::max(1.5f * end - 0.5f, 0.0f);
                constants_[3] = pw;
                constants_[4] = end;
            }
        }
        white_ = white;
        peak_ = peak;
        sdr_ = display_is_sdr;
        valid_ = true;
        return constants_;
    }
};

} // namespace temp_recomp
