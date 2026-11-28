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
// Carried forward from the projectâ€™s bundled runtime/gpu/palette.h.
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <memory>
#include <variant>
#include <stdexcept>
#include <atomic>
#include <utility>
#include <cstdlib>

namespace gpu {
// The reference disables both source hints and renderer hash reuse, so bounded
// comparisons include the complete ownership/bookkeeping cost of the change.
inline bool ImmutablePaletteHashEnabled(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_IMMUTABLE_PALETTE_HASH");
        if(!v||!std::strcmp(v,"1"))return true;if(!std::strcmp(v,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_IMMUTABLE_PALETTE_HASH must be 0 or 1");}();return enabled;
}
// Native BGRA colour table. No source header or source format encoding.
// Bytes remain readable until CPU consumption (Fence/WaitFence on the threaded
// backend). identity distinguishes active colour tables in the texture cache;
// resource optionally participates in Busy/WaitResource, like a vertex stream.
struct PaletteView {
    const uint32_t* colours = nullptr;
    uint32_t count = 0;
    uint32_t identity = 0;
    uint32_t resource = 0;
    uint32_t reserved = 0;
};
static_assert(sizeof(PaletteView)==24);

// Owned immutable colour-table version,shared by source packets and GPU images.
// Identity/count remain part of the version even when zero-padded colours match.
class PaletteVersion {
    using OwnedColours = std::unique_ptr<const uint32_t[]>;
    using SharedColours = std::shared_ptr<const PaletteVersion>;
    std::variant<OwnedColours, SharedColours> storage_;
    const uint32_t* colours_ = nullptr;
    // Zero is uncached. A real zero hash is recomputed without changing it.
    mutable std::atomic<uint64_t> hash_{0};
    uint32_t count_ = 0;
    uint32_t identity_;

    const SharedColours* Shared() const noexcept {
        return std::get_if<SharedColours>(&storage_);
    }
    std::span<const uint32_t> Colours() const noexcept { return {colours_, count_}; }

    void CopyColours(std::span<const uint32_t> colours) {
        auto storage = std::make_unique_for_overwrite<uint32_t[]>(colours.size());
        std::memcpy(storage.get(), colours.data(), colours.size_bytes());
        colours_ = storage.get();
        count_ = static_cast<uint32_t>(colours.size());
        storage_ = OwnedColours(std::move(storage));
    }
public:
    PaletteVersion(uint32_t identity, std::span<const uint32_t> colours) : identity_(identity) {
        if (!colours.data() || colours.empty() || colours.size() > 256)
            throw std::invalid_argument("Invalid native palette version");
        CopyColours(colours);
    }
protected:
    // Only the inline producer constructs aliases to const captured versions.
    PaletteVersion(uint32_t identity, SharedColours owner) : identity_(identity) {
        if (!owner || !owner->count_)
            throw std::invalid_argument("Invalid native palette version");
        colours_ = owner->colours_;
        count_ = owner->count_;
        const auto* backing = owner->Shared();
        storage_ = backing ? *backing : std::move(owner);
    }
public:
    PaletteVersion(const PaletteVersion& other) : identity_(other.identity_) {
        if (const auto* owner = other.Shared()) {
            storage_ = *owner;
            colours_ = other.colours_;
            count_ = other.count_;
        } else if (other.count_) {
            CopyColours(other.Colours());
        }
    }
    PaletteVersion(PaletteVersion&& other) noexcept : identity_(other.identity_) {
        *this = std::move(other);
    }
    PaletteVersion& operator=(const PaletteVersion& other) {
        if (this != &other) {
            PaletteVersion copy(other);
            *this = std::move(copy);
        }
        return *this;
    }
    PaletteVersion& operator=(PaletteVersion&& other) noexcept {
        if (this != &other) {
            storage_ = std::move(other.storage_);
            colours_ = std::exchange(other.colours_, nullptr);
            count_ = std::exchange(other.count_, 0);
            identity_ = other.identity_;
            hash_.store(0, std::memory_order_relaxed);
            other.hash_.store(0, std::memory_order_relaxed);
        }
        return *this;
    }
    // Exact native renderer hash of all256 zero-padded colours. Immutable
    // ownership permits reuse without a second colour cache or address guess.
    uint64_t ContentHash()const;
    bool Matches(uint32_t identity,std::span<const uint32_t>colours)const noexcept{
        return identity_ == identity && count_ == colours.size() &&
            (!count_ || colours_ == colours.data() || !std::memcmp(colours_, colours.data(), colours.size_bytes()));
    }
    bool Matches(const PaletteView&view)const noexcept{return view.colours&&view.count&&view.count<=256&&Matches(view.identity,{view.colours,view.count});}
    PaletteView View() const noexcept {
        return {colours_, count_, identity_, 0, 0};
    }
    size_t Bytes() const noexcept { return sizeof(*this) + Colours().size_bytes(); }
};
inline bool CopyPalette(const PaletteView& view, uint32_t (&out)[256]) {
    if (!view.colours || !view.count || view.count>256) return false;
    // Validate before any output write. Source may end at a page boundary.
    std::memcpy(out,view.colours,size_t(view.count)*sizeof(uint32_t));
    std::memset(out+view.count,0,(256-view.count)*sizeof(uint32_t));
    return true;
}
// Source conversion defaults on after validation. Unknown/0 retain the
// reference. Native applications can always supply PaletteView directly.
inline bool UseNativePaletteBindings(const char* value) {
    return !value || std::strcmp(value,"1")==0;
}
class PaletteSource {
public:
    virtual ~PaletteSource() = default;
    virtual PaletteView Capture(uint32_t resource) = 0;
    // Distinguish a supported absent colour table from an unknown source type.
    // Publish the view only after a complete successful capture.
    virtual bool CaptureRequired(uint32_t resource,PaletteView& view) {
        auto captured=Capture(resource);
        if(resource&&!captured.colours)return false;
        view=captured;return true;
    }
};
} // namespace gpu
