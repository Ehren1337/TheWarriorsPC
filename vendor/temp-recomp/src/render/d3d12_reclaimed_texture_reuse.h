#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace temp_recomp {

// A resource shape restricted to ordinary committed BC textures. Once the
// constant fields have been checked, the four remaining fields identify the
// complete native description. Default and explicit default alignment agree.
struct D3D12ReusableTextureShape {
    uint32_t width = 0;
    uint32_t height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    uint16_t levels = 0;

    static D3D12ReusableTextureShape Describe(const D3D12_RESOURCE_DESC& desc) noexcept {
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            desc.Layout != D3D12_TEXTURE_LAYOUT_UNKNOWN || desc.Flags != D3D12_RESOURCE_FLAG_NONE ||
            (desc.Alignment && desc.Alignment != D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) ||
            desc.DepthOrArraySize != 1 || desc.SampleDesc.Count != 1 || desc.SampleDesc.Quality ||
            !desc.Width || desc.Width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            !desc.Height || desc.Height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || !desc.MipLevels ||
            (desc.Format != DXGI_FORMAT_BC1_UNORM && desc.Format != DXGI_FORMAT_BC2_UNORM &&
             desc.Format != DXGI_FORMAT_BC3_UNORM))
            return {};
        const uint64_t block_bytes = desc.Format == DXGI_FORMAT_BC1_UNORM ? 8 : 16;
        if ((desc.Width + 3) / 4 * ((desc.Height + 3) / 4) * block_bytes <
            D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) return {};
        return {uint32_t(desc.Width), desc.Height, desc.Format, desc.MipLevels};
    }

    explicit operator bool() const noexcept { return width != 0; }
    bool operator==(const D3D12ReusableTextureShape&) const noexcept = default;
};

// Own one original allocation per admitted cohort. The caller supplies the
// fence of the actual last reading list after that list is submitted, and a
// completed value from the same queue. Neither probing nor reuse waits.
class D3D12ReclaimedTextureReuse {
    using Texture = Microsoft::WRL::ComPtr<ID3D12Resource>;
    struct Entry {
        Texture texture;
        D3D12ReusableTextureShape shape;
        uint64_t fence = 0;
        uint64_t keep_through = 0;
    };
    std::array<Entry, 4> entries_{};
    std::vector<Texture> duplicates_;
    uint64_t duplicate_fence_ = 0;

    static bool Completed(const Entry& entry, uint64_t completed) noexcept {
        return entry.fence && completed != UINT64_MAX && entry.fence <= completed;
    }

public:
    bool Contains(D3D12ReusableTextureShape shape) const noexcept {
        for (const auto& entry : entries_)
            if (entry.texture && entry.shape == shape) return true;
        return false;
    }

    bool Store(D3D12ReusableTextureShape shape, Texture& texture, uint64_t keep_through) noexcept {
        if (!shape || !texture || Contains(shape)) return false;
        for (auto& entry : entries_) {
            if (entry.texture) continue;
            entry = {std::move(texture), shape, 0, keep_through};
            return true;
        }
        return false;
    }

    // Admit one large cohort sweep at a time. Each removed texture keeps its
    // original queue lifetime, with release spread over later presentations.
    std::vector<Texture>* BeginDuplicateRetirement() noexcept {
        return duplicates_.empty() ? &duplicates_ : nullptr;
    }

    size_t PendingDuplicateCount() const noexcept { return duplicates_.size(); }

    void RetireCompletedDuplicates(uint64_t completed) noexcept {
        if (!duplicate_fence_ || completed == UINT64_MAX || completed < duplicate_fence_) return;
        constexpr unsigned releases_per_present = 2;
        for (unsigned i = 0; i < releases_per_present && !duplicates_.empty(); ++i)
            duplicates_.pop_back();
        if (duplicates_.empty()) {
            duplicate_fence_ = 0;
            std::vector<Texture>{}.swap(duplicates_);
        }
    }

    void Seal(uint64_t submitted) noexcept {
        if (!duplicates_.empty() && !duplicate_fence_) duplicate_fence_ = submitted;
        for (auto& entry : entries_) {
            if (entry.texture && !entry.fence) entry.fence = submitted;
        }
    }

    void Expire(uint64_t completed, uint64_t presented) noexcept {
        for (auto& entry : entries_) {
            if (entry.texture && entry.keep_through < presented && Completed(entry, completed)) entry = {};
        }
    }

    Texture Take(D3D12ReusableTextureShape shape, uint64_t completed, uint64_t presented) noexcept {
        for (auto& entry : entries_) {
            if (entry.texture && entry.shape == shape && presented <= entry.keep_through && Completed(entry, completed))
                return std::exchange(entry, Entry{}).texture;
        }
        return {};
    }
};

} // namespace temp_recomp
