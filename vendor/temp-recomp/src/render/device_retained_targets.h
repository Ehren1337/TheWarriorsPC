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
// Carried forward from runtime/xdk/device_retained_targets.h.
#pragma once

#include "native_graphics_backend.h"

#include <compare>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace temp_recomp {

struct RetainedBackingKey {
    uint64_t allocation;
    uint32_t address, format, width, height, pitch;
    gpu::SurfaceMemoryOrder order;
    bool depth;
    auto operator<=>(const RetainedBackingKey&) const = default;
};

inline RetainedBackingKey BackingKey(const gpu::RetainedTargetBinding& binding) {
    const auto& surface = binding.surface;
    const auto& layout = surface.storage.layout;
    return {binding.allocation, surface.native.identity, (surface.format >> 8) & 255u,
            layout.width, layout.height, layout.pitch, layout.order, binding.depth};
}

// One renderer resource can back multiple Xbox surface headers. The allocation
// identity excludes a different allocation that later reuses the same address.
inline bool OverlappingTargetRanges(const RetainedBackingKey& a, uint32_t a_size,
                                  const RetainedBackingKey& b, uint32_t b_size) {
    return a.depth == b.depth && a.allocation == b.allocation && a != b &&
        a_size && b_size && uint64_t(a.address) < uint64_t(b.address) + b_size &&
        uint64_t(b.address) < uint64_t(a.address) + a_size;
}

inline bool OverlappingTargetBacking(const gpu::RetainedTargetBinding& a, const gpu::RetainedTargetBinding& b) {
    return OverlappingTargetRanges(BackingKey(a), a.surface.storage.copy_bytes,
                                  BackingKey(b), b.surface.storage.copy_bytes);
}

class DeviceRetainedTargets {
    struct Entry {
        uint32_t bytes = 0;
        std::set<uint32_t> headers;
        gpu::RetainedRenderTargetPtr target;
    };
    std::map<RetainedBackingKey, Entry> targets_;

public:
    void ForgetAllocation(uint64_t allocation) {
        auto at = targets_.lower_bound({allocation});
        while (at != targets_.end() && at->first.allocation == allocation)
            at = targets_.erase(at);
    }

    void Forget(uint32_t header) {
        for (auto it = targets_.begin(); it != targets_.end();) {
            it->second.headers.erase(header);
            if (it->second.headers.empty()) it = targets_.erase(it);
            else ++it;
        }
    }

    void Remember(gpu::Backend& renderer, std::span<const gpu::RetainedTargetBinding> bindings) {
        std::map<RetainedBackingKey, Entry> pending;
        std::vector<gpu::RetainedTargetBinding> unique;
        unique.reserve(bindings.size());
        for (const auto& binding : bindings) {
            const auto header = gpu::SurfaceResource(binding.surface);
            const auto key = BackingKey(binding);
            if (!header || !key.allocation || !key.address || targets_.contains(key))
                throw std::logic_error("Invalid retained GPU backing identity");
            auto [at, inserted] = pending.try_emplace(key);
            at->second.headers.insert(header);
            if (inserted) {
                at->second.bytes = binding.surface.storage.copy_bytes;
                unique.push_back(binding);
            }
        }
        auto extracted = renderer.TakeRetainedRenderTargets(unique);
        if (extracted.size() != unique.size()) throw std::logic_error("Incomplete retained GPU target response");
        for (size_t i = 0; i < unique.size(); ++i) {
            const auto key = BackingKey(unique[i]);
            if (extracted[i]) pending.at(key).target = std::move(extracted[i]);
            else pending.erase(key);
        }
        targets_.merge(pending);
    }

    bool HasOverlappingTarget(const gpu::RetainedTargetBinding& binding) const {
        const auto key = BackingKey(binding);
        for (auto at = targets_.lower_bound({key.allocation}); at != targets_.end() && at->first.allocation == key.allocation; ++at)
            if (OverlappingTargetRanges(at->first, at->second.bytes, key, binding.surface.storage.copy_bytes))
                return true;
        return false;
    }

    bool DiscardOverlappingTarget(const gpu::RetainedTargetBinding& binding) {
        const auto key = BackingKey(binding);
        bool discarded = false;
        for (auto at = targets_.lower_bound({key.allocation}); at != targets_.end() && at->first.allocation == key.allocation;) {
            if (OverlappingTargetRanges(at->first, at->second.bytes, key, binding.surface.storage.copy_bytes)) {
                at = targets_.erase(at);
                discarded = true;
            } else {
                ++at;
            }
        }
        return discarded;
    }

    template<class ReadGuestDepth>
    bool RestoreIfPresent(gpu::Backend& renderer, gpu::RetainedTargetBinding binding,
                          ReadGuestDepth read_guest_depth) {
        auto found = targets_.find(BackingKey(binding));
        if (found == targets_.end()) return true;
        if (binding.depth) binding.guest_depth = read_guest_depth(binding);
        if (!renderer.RestoreRetainedRenderTarget(binding, found->second.target)) return false;
        targets_.erase(found);
        return true;
    }
};

} // namespace temp_recomp
