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

#include "../render/d3d12_host.h"
#include "app/app.h"
#include "core/display_pacing.h"
#include "../runtime/core/input.h"

namespace temp_recomp {

class XboxD3D12Host final : public D3D12Host {
public:
    D3D12HostBindings Bindings() override {
        const auto& settings = app::Get();
        return {settings.aniso, settings.vsync, app::UiLock(), app::kGame.ui,
                app::kGame.picture_top, app::kGame.picture_height, &settings.xbox_blur, input::PollPaused};
    }

    void* WindowHandle() const override { return app::Window(); }

    D3D12DisplayPreferences DisplayPreferences() const override {
        const bool pace = NativeDisplayPacing();
        return {app::PacingFrameCap(), app::Get().display_mode == app::DisplayMode::Windowed, pace};
    }

    D3D12RenderShape RenderShape(uint32_t guest_height) const override {
        return {app::RenderScale(guest_height), app::AspectWiden()};
    }

    void RenderScaleRefused(float kept) override { app::RenderScaleRefused(kept); }

    float TargetAspect() const override { return app::TargetAspect(); }

    D3D12HdrMode HdrMode() const override {
        switch (app::HdrWanted()) {
        case app::HdrMode::Off: return D3D12HdrMode::Off;
        case app::HdrMode::Auto: return D3D12HdrMode::Auto;
        case app::HdrMode::On: return D3D12HdrMode::On;
        }
        return D3D12HdrMode::Off;
    }

    D3D12HdrLevels HdrLevels() const override { return {app::PaperWhiteNits(), app::PeakNits()}; }

    void PublishHdrStatus(const D3D12HdrStatus& status) override {
        app::SetHdr({status.active, status.display_capable, status.display_max_nits, status.reason});
    }

    std::filesystem::path CaptureDirectoryBase() const override { return app::ExeDir(); }
    void Pace() override { app::Pace(); }
};

} // namespace temp_recomp

