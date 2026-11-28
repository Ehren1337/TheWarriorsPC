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
// Carried forward from runtime/xdk/framebuffer_ownership.h.
#pragma once

#include <array>
#include <map>
#include <span>
#include <stdexcept>
#include <utility>

#include "../../runtime/guest_backing_lease.h"
#include "../../runtime/guest_memory.h"

namespace temp_recomp {

// The graphics producer serializes access. Active backing may rotate between
// color headers. Detached entries retain their final backing for a late release.
class FramebufferOwnership {
    enum class State { Attached, Detached, Destroying };

    struct Backing {
        uint32_t base = 0;
        uint32_t bytes = 0;
        mem::PhysicalAllocationOwner owner;
    };
    struct Surface {
        Backing backing;
        State state = State::Attached;
        bool depth = false;
    };

    static constexpr size_t MaxSurfaces = 4;
    static constexpr uint32_t SurfaceType = 0x50000;
    static constexpr uint32_t TypeMask = 0x70000;
    static constexpr uint32_t ReferenceMask = 0x78ffff;
    static constexpr uint32_t InternalRef = 0x80000;
    std::map<uint32_t, Surface> surfaces_;
    size_t attached_ = 0;
    bool published_ = false;

public:
    // Both allocations belong exclusively to the creating transaction. It
    // keeps responsibility for rolling them back until Adopt succeeds.
    void Adopt(uint32_t header, uint32_t data, uint32_t bytes, bool depth) {
        if (header < mem::kSystemBase || header >= mem::kSystemBase + mem::kSystemSize ||
            !data || !bytes || published_ || attached_ == MaxSurfaces || surfaces_.contains(header))
            throw std::logic_error("Invalid native framebuffer allocation");
        for (const auto& entry : surfaces_)
            if (entry.second.backing.base == data) throw std::logic_error("Repeated native framebuffer allocation");
        mem::BackingLease lease;
        auto owner = lease.RetainPhysicalAllocation(data, bytes);
        if (!owner || owner.AllocationBase(lease) != data || mem::AllocationSize(header) < 24)
            throw std::logic_error("Native framebuffer allocation is unavailable");
        surfaces_.try_emplace(header, Surface{Backing{data, bytes, std::move(owner)}, State::Attached, depth});
        ++attached_;
    }

    void Publish() {
        if (!attached_ || published_) throw std::logic_error("Invalid framebuffer publication");
        published_ = true;
    }

    // Called before device publication on rollback. These headers have never
    // been exposed to the guest and there can be no GPU or guest users.
    void AbortUnpublished() {
        if (published_) throw std::logic_error("Cannot roll back a published framebuffer");
        for (auto at = surfaces_.begin(); at != surfaces_.end();) {
            if (at->second.state != State::Attached) {
                ++at;
                continue;
            }
            mem::FreeContiguous(at->second.backing.base);
            mem::FreeSystem(at->first);
            at = surfaces_.erase(at);
        }
        attached_ = 0;
    }

    template<class ReadWord>
    void DetachAfterIdle(std::span<const uint32_t> colors, uint32_t depth, ReadWord read) {
        if (!published_ || colors.empty() || colors.size() > MaxSurfaces - 1 ||
            colors.size() + (depth ? 1 : 0) != attached_)
            throw std::logic_error("Native framebuffer set changed");

        std::array<Surface*, MaxSurfaces> slots{};
        std::array<uint32_t, MaxSurfaces> data{};
        for (size_t i = 0; i < attached_; ++i) {
            const bool is_depth = i == colors.size();
            const auto header = is_depth ? depth : colors[i];
            const auto at = surfaces_.find(header);
            if (at == surfaces_.end() || at->second.state != State::Attached ||
                at->second.depth != is_depth || (read(header) & TypeMask) != SurfaceType || read(header + 20))
                throw std::logic_error("Invalid native framebuffer header");
            slots[i] = &at->second;
            for (size_t j = 0; j < i; ++j)
                if (slots[j] == slots[i]) throw std::logic_error("Repeated native framebuffer header");
            data[i] = read(header + 4);
        }

        std::array<size_t, MaxSurfaces> selected{};
        std::array<bool, MaxSurfaces> used{};
        mem::BackingLease lease;
        for (size_t i = 0; i < attached_; ++i) {
            size_t match = 0;
            for (; match < attached_; ++match) {
                const auto& candidate = slots[match]->backing;
                if (!used[match] && slots[i]->depth == slots[match]->depth &&
                    mem::PhysicalFromVirtualInline(candidate.base) == data[i] &&
                    candidate.owner.LiveIdentity(lease, candidate.base, candidate.bytes)) break;
            }
            if (match == attached_) throw std::logic_error("Native framebuffer backing changed");
            selected[i] = match;
            used[match] = true;
        }

        // The entire permutation was validated. No guest or renderer callback
        // runs while moving backing ownership between the headers.
        std::array<Backing, MaxSurfaces> backing{};
        for (size_t i = 0; i < attached_; ++i) backing[i] = std::move(slots[i]->backing);
        for (size_t i = 0; i < attached_; ++i) {
            slots[i]->backing = std::move(backing[selected[i]]);
            slots[i]->state = State::Detached;
        }
        attached_ = 0;
        published_ = false;
    }

    uint64_t DetachedAllocationIdentity(uint32_t header, uint32_t physical) const {
        const auto at = surfaces_.find(header);
        if (at == surfaces_.end() || at->second.state != State::Detached) return 0;
        const auto& storage = at->second.backing;
        if (mem::PhysicalFromVirtualInline(storage.base) != physical) return 0;
        mem::BackingLease lease;
        return storage.owner.LiveIdentity(lease, storage.base, storage.bytes);
    }

    template<class ReadWord, class BeforeFree>
    bool Destroy(uint32_t header, ReadWord read, BeforeFree before_free) {
        const auto at = surfaces_.find(header);
        if (at == surfaces_.end()) return false;
        auto& surface = at->second;
        const auto common = read(header);
        const auto refs = common & ReferenceMask;
        if (surface.state != State::Detached || (common & TypeMask) != SurfaceType ||
            (refs != 0 && refs != 1 && refs != InternalRef) || read(header + 20) ||
            read(header + 4) != mem::PhysicalFromVirtualInline(surface.backing.base))
            throw std::logic_error("Native framebuffer destroyed with a live or changed owner");

        // The original unregister can call back into guest code. Keep the
        // allocation alive across it and disallow recursive destruction.
        surface.state = State::Destroying;
        try {
            before_free();
        } catch (...) {
            surface.state = State::Detached;
            throw;
        }
        mem::FreeContiguous(surface.backing.base);
        mem::FreeSystem(header);
        surfaces_.erase(at);
        return true;
    }
};

} // namespace temp_recomp
