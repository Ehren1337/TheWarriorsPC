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
// Display gamma lookup adapted from the project's bundled D3D12 renderer.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace temp_recomp {

class D3D12GammaRamp {
    static constexpr unsigned Entries = 256;
    static constexpr unsigned RampBytes = Entries * 3;
    static constexpr unsigned LookupBytes = Entries * 4;
    using Ramp = std::array<uint8_t, RampBytes>;

    inline static constexpr Ramp identity_ = [] {
        Ramp ramp{};
        for (unsigned i = 0; i < Entries; ++i)
            ramp[i] = ramp[Entries + i] = ramp[Entries * 2 + i] = uint8_t(i);
        return ramp;
    }();

    Ramp desired_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> lookup_;
    D3D12_RESOURCE_STATES state_ = D3D12_RESOURCE_STATE_COPY_DEST;
    bool has_ramp_ = false;
    bool pending_ = false;
    bool enabled_ = false;

    HRESULT CreateLookup(ID3D12Device& device) {
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width = Entries;
        description.Height = 1;
        description.DepthOrArraySize = 1;
        description.MipLevels = 1;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        auto result = device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&lookup_));
        return SUCCEEDED(result) && !lookup_ ? E_UNEXPECTED : result;
    }

public:
    D3D12GammaRamp() = default;
    D3D12GammaRamp(const D3D12GammaRamp&) = delete;
    D3D12GammaRamp& operator=(const D3D12GammaRamp&) = delete;

    struct Update {
        bool changed;
        bool replaced_overlay_black;
    };
    struct Statistics {
        int mean;
        int maximum;
    };

    // The source path can request a genuinely black ramp. The overlay path
    // keeps the framebuffer visible when a title uses a black ramp for video.
    Update Set(const uint8_t* ramp, bool overlay_policy) {
        const bool overlay_black = overlay_policy &&
            std::all_of(ramp, ramp + RampBytes, [](uint8_t value) { return value == 0; });
        const auto* next = overlay_black ? identity_.data() : ramp;
        if (has_ramp_ && std::memcmp(desired_.data(), next, RampBytes) == 0)
            return {false, overlay_black};
        std::memcpy(desired_.data(), next, RampBytes);
        has_ramp_ = true;
        pending_ = true;
        return {true, overlay_black};
    }

    Statistics RampStatistics() const noexcept {
        int sum = 0;
        int maximum = 0;
        for (uint8_t value : desired_) {
            sum += value;
            maximum = std::max(maximum, int(value));
        }
        return {sum / int(RampBytes), maximum};
    }

    bool Enabled() const noexcept { return enabled_; }
    bool Pending() const noexcept { return pending_; }
    ID3D12Resource* Lookup() const noexcept { return lookup_.Get(); }

    // The renderer owns the command-list ordering and the upload slice lifetime.
    // Publish the new shader state only after the GPU copy has been recorded.
    template<class Upload, class Transition, class Commands>
    HRESULT Prepare(ID3D12Device& device, Upload upload, Transition transition, Commands commands) {
        if (pending_) {
            if (!lookup_) {
                const auto result = CreateLookup(device);
                if (FAILED(result)) return result;
            }
            auto slice = upload(LookupBytes + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT,
                                D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            if (!slice.cpu || !slice.res || slice.off % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT)
                throw std::runtime_error("invalid gamma lookup upload slice");
            for (unsigned i = 0; i < Entries; ++i) {
                const auto px = slice.cpu + 4 * i;
                px[0] = desired_[2 * Entries + i];
                px[1] = desired_[Entries + i];
                px[2] = desired_[i];
                px[3] = 255;
            }
            transition(lookup_.Get(), state_, D3D12_RESOURCE_STATE_COPY_DEST);
            const D3D12_TEXTURE_COPY_LOCATION destination{lookup_.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            D3D12_TEXTURE_COPY_LOCATION source{slice.res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
            source.PlacedFootprint.Offset = slice.off;
            source.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, Entries, 1, 1, LookupBytes};
            commands()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            enabled_ = desired_ != identity_;
            pending_ = false;
        }
        if (lookup_)
            transition(lookup_.Get(), state_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        return S_OK;
    }
};

} // namespace temp_recomp
