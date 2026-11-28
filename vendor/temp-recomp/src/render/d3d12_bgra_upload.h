// Direct full-surface BGRA staging, independent of the Xbox surface layout.
#pragma once

#include "d3d12_upload.h"
#include <array>

namespace temp_recomp {
// The frame owns these textures. Rotate three to keep staging independent of
// recent blits. Reset the borrowed references on every command-list begin.
class D3D12BgraScratch {
public:
    static constexpr size_t Slots = 3;

private:
    std::array<ID3D12Resource*, Slots> resources_{};
    uint32_t width_ = 0, height_ = 0;
    size_t next_ = 0;

public:
    ID3D12Resource* Find(uint32_t width, uint32_t height) const noexcept {
        return width_ == width && height_ == height ? resources_[next_] : nullptr;
    }

    void Remember(uint32_t width, uint32_t height, ID3D12Resource* resource) noexcept {
        if (width_ != width || height_ != height) {
            Reset();
            width_ = width;
            height_ = height;
        }
        resources_[next_] = resource;
        if (++next_ == resources_.size()) next_ = 0;
    }

    void Reset() noexcept { resources_ = {}; next_ = 0; }
};

inline bool CanCopyFullBgraSurface(const D3D12_RESOURCE_DESC& target, uint32_t width, uint32_t height,
                                   const float uv[4], float range, bool overlay) noexcept {
    // The reference blit samples one texel per pixel, with no crop, scaling,
    // blending, or color adjustment. Restrict the path to ordinary 8-bit targets.
    return !overlay && range == 1.0f && uv[0] == 0 && uv[1] == 0 && uv[2] == 1 && uv[3] == 1 &&
           width && height && width <= 2048 && height <= 2048 &&
           target.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
           target.Format == DXGI_FORMAT_B8G8R8A8_UNORM && target.Width == width && target.Height == height &&
           target.SampleDesc.Count == 1 && !target.SampleDesc.Quality &&
           target.DepthOrArraySize == 1 && target.MipLevels == 1;
}

inline void RecordFullBgraSurface(ID3D12GraphicsCommandList& commands, ID3D12Resource& target,
                                  const D3D12UploadSlice& staged, uint32_t width, uint32_t height,
                                  uint32_t pitch) noexcept {
    D3D12_TEXTURE_COPY_LOCATION destination{&target, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION source{staged.res, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    source.PlacedFootprint = {staged.off, {DXGI_FORMAT_B8G8R8A8_UNORM, width, height, 1, pitch}};
    commands.CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
}
} // namespace temp_recomp
