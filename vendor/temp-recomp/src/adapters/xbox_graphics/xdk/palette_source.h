#pragma once
#include "gpu/palette.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include <array>

namespace xdk {
// Snapshot only the header, as the old command recorder did. Colour bytes stay
// borrowed until CPU consumption; source locks/fences protect their lifetime.
class NativePaletteSource final : public gpu::PaletteSource {
    static gpu::PaletteView CaptureKnown(uint32_t resource,bool& known) {
        known=!resource;
        if (!resource) return {};
        std::array<uint32_t,3> header;
        std::memcpy(header.data(),kernel::HostPtr(resource),sizeof(header));
        if ((header[0] & 0x70000) != 0x30000) return {};
        known=true;
        const uint32_t address=mem::VirtualFromPhysical(header[1]);
        if (!address) return {}; // Supported absence; no source header is needed.
        return {static_cast<const uint32_t*>(kernel::HostPtr(address)),
                256u>>(header[0]>>30),address,resource,0};
    }
public:
    gpu::PaletteView Capture(uint32_t resource) override {bool known;return CaptureKnown(resource,known);}
    bool CaptureRequired(uint32_t resource,gpu::PaletteView& view) override {
        bool known;auto captured=CaptureKnown(resource,known);
        if(!known)return false;
        view=captured;return true;
    }
};
} // namespace xdk
