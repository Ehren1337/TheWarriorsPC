#pragma once
#include "../runtime/host_write_exclusion.h"
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace temp_recomp {
struct SurfaceMemoryView {
    std::span<uint8_t> bytes;
    uint32_t pitch = 0;
};

inline bool ValidSurfaceRows(SurfaceMemoryView view, uint32_t width, uint32_t height) {
    const uint64_t row = uint64_t(width) * 4;
    return view.bytes.data() && width && height && row <= view.pitch &&
           uint64_t(height - 1) * view.pitch + row <= view.bytes.size();
}

inline bool SurfaceRowsChanged(SurfaceMemoryView view, uint32_t width, uint32_t height,
                               std::span<const uint8_t> previous) {
    const uint64_t row = uint64_t(width) * 4;
    if (!ValidSurfaceRows(view, width, height) || row * height > previous.size()) return false;
    for (uint32_t y = 0; y < height; ++y)
        if (std::memcmp(view.bytes.data() + size_t(y) * view.pitch,
                        previous.data() + size_t(y) * row, size_t(row))) return true;
    return false;
}

// Matches the existing CPU-overlay rule: changed RGB becomes opaque; untouched
// pixels are transparent. Caller owns disjoint snapshot and scratch storage.
// Set clear_overlay=false only when the output is already transparent.
inline bool MergeSurfaceRows(SurfaceMemoryView view, uint32_t width, uint32_t height,
                             std::span<uint8_t> previous, std::span<uint8_t> overlay,
                             bool clear_overlay = true) {
    const uint64_t row = uint64_t(width) * 4;
    if (!ValidSurfaceRows(view, width, height) || row * height > previous.size() ||
        row * height > overlay.size()) return false;
    if (clear_overlay) std::memset(overlay.data(), 0, size_t(row * height));
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            const auto* pixel = view.bytes.data() + size_t(y) * view.pitch + size_t(x) * 4;
            const size_t at = size_t(y) * row + size_t(x) * 4;
            if (!std::memcmp(pixel, previous.data() + at, 4)) continue;
            std::memcpy(previous.data() + at, pixel, 4);
            std::memcpy(overlay.data() + at, pixel, 3);
            overlay[at + 3] = 255;
        }
    return true;
}

// Callers have already validated their source and destination row extents.
inline void PublishSurfaceRows(uint8_t* destination, uint32_t destination_pitch,
                               const uint8_t* source, uint32_t source_pitch,
                               size_t row_bytes, uint32_t height) {
    if (!height || !row_bytes) return;
    const size_t extent = size_t(height - 1) * destination_pitch + row_bytes;
    const auto write = HostWriteExclusion::AdmitNativeStore(destination, extent);
    for (uint32_t y = 0; y < height; ++y)
        std::memcpy(destination + size_t(y) * destination_pitch,
                    source + size_t(y) * source_pitch, row_bytes);
}

// Validate every row before writing. Last-row padding need not be mapped; both
// source and destination padding remain untouched. Native readback uses this too.
inline bool StoreSurfaceRows(SurfaceMemoryView destination, uint32_t width, uint32_t height,
                             std::span<const uint8_t> source, uint32_t source_pitch) {
    const uint64_t row = uint64_t(width) * 4;
    if (!ValidSurfaceRows(destination, width, height) || source_pitch < row ||
        uint64_t(height - 1) * source_pitch + row > source.size()) return false;
    PublishSurfaceRows(destination.bytes.data(), destination.pitch, source.data(), source_pitch,
                       size_t(row), height);
    return true;
}

// Refresh a packed snapshot from mapped rows, reusing its allocation.
inline bool PackSurfaceRows(std::vector<uint8_t>& snapshot, uint32_t width, uint32_t height,
                            std::span<const uint8_t> source, uint32_t pitch) {
    const uint64_t row = uint64_t(width) * 4;
    if (!width || !height || row > pitch ||
        uint64_t(height - 1) * pitch + row > source.size()) return false;
    snapshot.resize(size_t(row * height));
    for (uint32_t y = 0; y < height; ++y)
        std::memcpy(snapshot.data() + size_t(y) * row, source.data() + size_t(y) * pitch, size_t(row));
    return true;
}

// Same seed, sample locations and chain as the original surface signature.
template<class Hash>
inline uint64_t SurfaceBytesSignature(std::span<const uint8_t> bytes, uint32_t total, Hash hash, uint64_t seed) {
    if (total > bytes.size()) throw std::out_of_range("Surface signature exceeds memory view");
    uint64_t signature = hash(&total, sizeof(total), seed);
    if (total <= 65536) return hash(bytes.data(), total, signature);
    for (uint32_t sample = 0; sample < 64; ++sample)
        signature = hash(bytes.data() + uint64_t(total - 64) * sample / 63, 64, signature);
    return signature;
}
} // namespace temp_recomp
