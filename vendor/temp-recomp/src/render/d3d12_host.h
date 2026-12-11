#pragma once

#include "d3d12_hdr_settings.h"

#include <cstdint>
#include <filesystem>
#include <mutex>

namespace temp_recomp {

// The bound settings and synchronization object live at least as long as the
// renderer, including work performed by its render thread. Read live settings
// with the host's existing thread and settings-update rules.
struct D3D12HostBindings {
    const uint32_t& anisotropy;
    const bool& vsync;
    std::recursive_mutex& overlay_lock;
    void (*draw_overlay)(double fps) = nullptr;
    uint32_t picture_top = 0;
    uint32_t picture_height = 0;
    const bool* xbox_blur = nullptr;            // the console's texture blur filters; null: on
    void (*poll_paused)(float seconds) = nullptr;  // about 60 times a second while held for a pause
};

struct D3D12DisplayPreferences {
    uint32_t frame_cap;
    bool windowed;
    bool pace_before_present;
};

struct D3D12RenderShape {
    float scale;
    float widen;
};

class D3D12Host {
public:
    virtual ~D3D12Host() = default;
    virtual D3D12HostBindings Bindings() = 0;
    virtual void* WindowHandle() const = 0;
    virtual D3D12DisplayPreferences DisplayPreferences() const = 0;
    virtual D3D12RenderShape RenderShape(uint32_t guest_height) const = 0;
    // A changed shape whose targets the GPU could not make: the renderer stays at kept and asks for it from now on.
    virtual void RenderScaleRefused(float kept) { (void)kept; }
    virtual float TargetAspect() const = 0;
    virtual D3D12HdrMode HdrMode() const = 0;
    virtual D3D12HdrLevels HdrLevels() const = 0;
    virtual void PublishHdrStatus(const D3D12HdrStatus&) = 0;
    virtual std::filesystem::path CaptureDirectoryBase() const = 0;
    virtual void Pace() = 0;
};

} // namespace temp_recomp

