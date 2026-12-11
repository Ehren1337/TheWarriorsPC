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
// Carried forward from runtime/xdk/device_release_host.inc.
#pragma once

#include "framebuffer_ownership.h"
#include "../../render/device_retained_targets.h"
#include "../../render/fixed_depth_publication.h"
#include "../../render/guest_depth_seed.h"

#include <algorithm>
#include <optional>

namespace temp_recomp {

// Graphics producer owns this ledger. The Xbox adapter supplies resource
// headers and the current renderer; retained backing spans use the SDK allocator.
template<class Host>
class DeviceTargetOwnership {
    DeviceRetainedTargets retained_targets_;
    static constexpr uint32_t kExternalSurfaceReferences = 0xffff;
    std::map<uint32_t, bool> rebound_framebuffers_;
    std::map<RetainedBackingKey, gpu::RetainedTargetBinding> selected_backings_;
    std::set<RetainedBackingKey> materialized_aliases_;
    std::set<uint64_t> exact_color_allocations_;

    // The original resource destructor still owns the header and decides whether
    // to free the pixels. The pin makes the allocation identity stable across a
    // renderer reset, including when the physical pages are owned by the caller.
    struct TrackedTitleTarget {
        gpu::RetainedTargetBinding binding;
        mem::PhysicalAllocationOwner storage;
        bool used = false;
    };
    std::map<uint32_t, TrackedTitleTarget> title_targets_;
    // A superseded binding can still own queued GPU work. A later bind of the
    // same live backing consumes its previous selection in this generation.
    std::map<RetainedBackingKey, TrackedTitleTarget> prior_title_targets_;
    // Destroyed title targets in prior_title_targets_ that RetireDestroyedTitleTargets has not seen yet, and
    // whether each was a level of a texture.
    std::map<RetainedBackingKey, bool> destroyed_title_targets_;

    // The formats PreserveNativeFramebuffer publishes exactly.
    static bool QualifiedCopyBack(const gpu::RetainedTargetBinding& binding) {
        const auto format = (binding.surface.format >> 8) & 0xff;
        return binding.depth ? IsFixedDepth(format) || IsFloat16Depth(format) || IsF24Depth(format)
                             : format == 0x12 || format == 0x1e;
    }

    static bool SameTitleTarget(const TrackedTitleTarget& tracked, const gpu::Surface& source, bool depth) {
        const auto& previous = tracked.binding.surface;
        return tracked.binding.depth == depth && previous.native.identity == mem::VirtualFromPhysical(source.data) &&
               previous.format == source.format && previous.size == source.size;
    }

    static bool LiveTitleTarget(const TrackedTitleTarget& tracked, const mem::BackingLease& lease) {
        const auto& surface = tracked.binding.surface;
        return tracked.storage.LiveIdentity(lease, surface.native.identity, surface.storage.copy_bytes) ==
               tracked.binding.allocation;
    }

    static bool LiveTitleTarget(const TrackedTitleTarget& tracked) {
        const mem::BackingLease lease;
        return LiveTitleTarget(tracked, lease);
    }

    static TrackedTitleTarget CaptureTitleTarget(const gpu::Surface& source, bool depth) {
        gpu::Surface surface;
        if (!Host::CaptureReturnSurface(source, surface))
            throw std::invalid_argument("Cannot capture native title target");
        mem::BackingLease lease;
        auto owner = lease.RetainPhysicalAllocation(surface.native.identity, surface.storage.copy_bytes);
        const auto identity = owner.LiveIdentity(lease, surface.native.identity, surface.storage.copy_bytes);
        if (!identity) throw std::invalid_argument("Title target requires live Xbox backing");
        return {{std::move(surface), identity, depth}, std::move(owner)};
    }

    static std::shared_ptr<const std::vector<uint8_t>> ReadHeldGuestDepth(const gpu::RetainedTargetBinding& binding) {
        const uint32_t address = binding.surface.native.identity;
        const uint32_t bytes = binding.surface.storage.copy_bytes;
        if (!bytes || bytes > TargetSnapshot::DefaultLimit)
            throw std::length_error("Held guest depth exceeds the upload limit");
        const mem::BackingLease lease;
        const auto owner = lease.RetainPhysicalAllocation(address, bytes);
        if (owner.LiveIdentity(lease, address, bytes) != binding.allocation)
            throw std::logic_error("Held guest depth backing changed before restore");
        const auto* source = static_cast<const uint8_t*>(Host::Pointer(address));
        return std::make_shared<const std::vector<uint8_t>>(source, source + bytes);
    }

    void PreserveNativeFramebuffer(const gpu::RetainedTargetBinding& binding) {
        const auto& surface = binding.surface;
        const bool depth = binding.depth;
        const uint32_t data = surface.native.identity;
        const uint32_t bytes = surface.storage.copy_bytes;
        const auto& layout = surface.storage.layout;
        if (!depth) {
            if (exact_color_allocations_.contains(binding.allocation)) Host::Backend()->SyncAliasedColor(data, bytes);
            else Host::Backend()->Sync(data, bytes);
            return;
        }

        const auto format = (surface.format >> 8) & 0xff;
        const bool floating = IsFloat16Depth(format);
        const bool float24 = IsF24Depth(format);
        const uint32_t unit = (floating || IsDepth16(format)) ? 2 : 4;
        if ((!IsFixedDepth(format) && !floating && !float24) || layout.unit_bytes != unit ||
            layout.width != surface.native.width || layout.height != surface.native.height ||
            layout.block_width != 1 || layout.block_height != 1 || !bytes)
            throw std::logic_error("Invalid retained depth layout");
        // Exact export consumes an immutable native description, like queued draws.
        const auto& captured = surface;
        std::shared_ptr<const TargetSnapshot> snapshot;
        if (!float24 && Host::Backend()->SupportsPackedDepthReadback()) {
            // Only the completed logical readback is borrowed here. Keep the
            // allocator lease out of the wait on the D3D12 owner thread.
            auto readback = Host::Backend()->ReadGuestLinearDepth(captured);
            if (readback.size) {
                mem::BackingLease backing;
                if (!backing.Contains(data, bytes)) throw std::logic_error("Missing retained native depth backing");
                const CopyWriteView output{layout, {static_cast<uint8_t*>(Host::Pointer(data)), bytes}};
                const bool mapped = readback.native_pitch != 0;
                const bool published = mapped ? floating &&
                    PublishFloat16Depth(output, readback.native, readback.Bytes(), readback.native_pitch) :
                    PublishPackedDepth(output, readback.Bytes());
                if (!published) throw std::logic_error("Cannot publish completed native depth backing");
                return;
            }
            snapshot = std::move(readback.exact);
            if (!snapshot) return; // The renderer did not create a texture for this surface.
        } else {
            try {
                snapshot = Host::Backend()->ExportTarget(captured, true);
            } catch (const gpu::RenderTargetNotResident&) {
                return;
            }
        }
        if (!snapshot) throw std::logic_error("Retained native depth snapshot unavailable");
        mem::BackingLease backing;
        if (!backing.Contains(data, bytes)) throw std::logic_error("Missing retained native depth backing");
        const CopyWriteView output{layout, {static_cast<uint8_t*>(Host::Pointer(data)), bytes}};
        const bool published = float24 ? PublishExactFloat24Depth(output, *snapshot) :
            floating ? PublishExactFloat16Depth(output, *snapshot) :
                       PublishExactFixedDepth(output, *snapshot);
        if (!published) throw std::logic_error("Cannot publish retained native depth backing");
    }

    gpu::RetainedTargetBinding CapturedHeldFramebuffer(uint32_t header, bool depth) {
        const auto resource = Host::ReadSurface(header);
        const auto identity = Host::Framebuffers().DetachedAllocationIdentity(header, resource.data);
        gpu::Surface surface;
        if (!identity || !Host::CaptureRequiredSurface(resource, surface))
            throw std::logic_error("Retained framebuffer lost its guest allocation");
        return {std::move(surface), identity, depth};
    }


    void SelectTitleTargetBacking(const gpu::RetainedTargetBinding& binding) {
        if (!Host::Backend()->SupportsRetainedRenderTargets()) return;
        const auto key = BackingKey(binding);
        if (selected_backings_.contains(key)) return;
        const auto first = selected_backings_.lower_bound({key.allocation});
        std::vector<gpu::RetainedTargetBinding> replaced;
        for (auto at = first; at != selected_backings_.end() && at->first.allocation == key.allocation; ++at)
            if (OverlappingTargetBacking(at->second, binding))
                replaced.push_back(at->second);

        const bool retired_overlap = retained_targets_.HasOverlappingTarget(binding);
        if (!replaced.empty() || retired_overlap) {
            if (!binding.depth) exact_color_allocations_.insert(binding.allocation);
            // The source queue was walked before SetRenderTarget reaches here.
            // Complete and publish the old owners before interpreting these bytes
            // as the new Xbox layout. Retire their textures before they can be read
            // again or published out of order at device release.
            for (const auto& old : replaced) PreserveNativeFramebuffer(old);
            const auto& surface = binding.surface;
            auto seed = std::make_unique<GuestAliasTargetSeed>();
            const size_t bytes = surface.storage.copy_bytes;
            if (bytes > TargetSnapshot::DefaultLimit)
                throw std::length_error("Aliased Xbox target backing exceeds the snapshot limit");
            {
                const mem::BackingLease lease;
                auto live = lease.RetainPhysicalAllocation(key.address, uint32_t(bytes));
                if (live.LiveIdentity(lease, key.address, uint32_t(bytes)) != key.allocation)
                    throw std::logic_error("Aliased Xbox target backing has been replaced");
                const auto* first = static_cast<const uint8_t*>(Host::Pointer(key.address));
                seed->bytes.assign(first, first + bytes);
            }
            std::vector<gpu::RetainedRenderTargetPtr> retired;
            if (!replaced.empty()) {
                retired = Host::Backend()->TakeRetainedRenderTargets(replaced);
                if (retired.size() != replaced.size())
                    throw std::runtime_error("Incomplete alias-target retirement");
            }
            gpu::RetainedRenderTargetPtr owner = std::move(seed);
            try {
                if (!Host::Backend()->RestoreRetainedRenderTarget(binding, owner))
                    throw std::runtime_error("Aliased Xbox target upload failed");
            } catch (...) {
                for (size_t i = 0; i < retired.size(); ++i) {
                    if (retired[i] && !Host::Backend()->RestoreRetainedRenderTarget(replaced[i], retired[i]))
                        throw std::runtime_error("Could not restore an old Xbox view after alias upload failure");
                }
                throw;
            }
            for (const auto& old : replaced) {
                const auto previous = BackingKey(old);
                selected_backings_.erase(previous);
                materialized_aliases_.insert(previous);
            }
            retained_targets_.DiscardOverlappingTarget(binding);
        }
        selected_backings_.emplace(key, binding);
        materialized_aliases_.erase(key);
    }

    void RebindTitleTarget(uint32_t header, bool depth) {
        const auto source = Host::ReadSurface(header);
        auto at = title_targets_.find(header);
        if (at == title_targets_.end()) {
            at = title_targets_.try_emplace(header, CaptureTitleTarget(source, depth)).first;
        } else if (!SameTitleTarget(at->second, source, depth) || !LiveTitleTarget(at->second)) {
            auto next = CaptureTitleTarget(source, depth);
            if (at->second.used) {
                const auto old = BackingKey(at->second.binding);
                prior_title_targets_.try_emplace(old, std::move(at->second));
            }
            retained_targets_.Forget(header);
            at->second = std::move(next);
        }
        auto& target = at->second;
        SelectTitleTargetBacking(target.binding);
        if (!Host::Backend() || !retained_targets_.RestoreIfPresent(*Host::Backend(), target.binding, ReadHeldGuestDepth))
            throw std::logic_error("Retained title target could not attach to the replacement renderer");
        prior_title_targets_.erase(BackingKey(target.binding));
        target.used = true;
    }

    void DiscardReleasedBacking(const TrackedTitleTarget& tracked) {
        const auto identity = tracked.binding.allocation;
        uint32_t first, bytes;
        {
            const mem::BackingLease lease;
            if (LiveTitleTarget(tracked, lease)) return;
            first = tracked.storage.AllocationBase(lease);
            bytes = tracked.storage.AllocationBytes(lease);
        }
        if (!first || !bytes) throw std::logic_error("Released target has no pinned physical allocation");
        // The original free has marked the span logically dead, but the tracked
        // physical owner keeps it unreusable until the worker clears CPU access.
        Host::Backend()->DiscardRenderTargetBacking(first, bytes);
        retained_targets_.ForgetAllocation(identity);
        exact_color_allocations_.erase(identity);
        const auto erase_allocation = [&](auto& table) {
            auto at = table.lower_bound({identity});
            while (at != table.end() && at->first.allocation == identity)
                at = table.erase(at);
        };
        erase_allocation(selected_backings_);
        auto materialized = materialized_aliases_.lower_bound({identity});
        while (materialized != materialized_aliases_.end() && materialized->allocation == identity)
            materialized = materialized_aliases_.erase(materialized);
        erase_allocation(prior_title_targets_);
        std::erase_if(title_targets_, [&](const auto& row) { return row.second.binding.allocation == identity; });
    }

    // On the console a target's memory holds what the GPU last drew into it, and the CPU writes over it
    // later. A destroyed target written back at a later overlap would overwrite what the title stored there
    // since: Midnight Club 3 frees the memory of a depth texture whose level it destroyed, puts objects there,
    // and 88 s later binds a new depth buffer inside it. So a destroyed target whose memory stays allocated
    // (the title's own heap) is forgotten here. A surface of its own is written back first and its image
    // dropped; a texture's level keeps its image for the texture, which may still be drawn with. Targets
    // whose memory the destroy freed are discarded as before.
    void RetireDestroyedTitleTargets() {
        if (!Host::Backend() || !Host::Backend()->SupportsRetainedRenderTargets()) {
            destroyed_title_targets_.clear();
            return;
        }
        while (!destroyed_title_targets_.empty()) {
            const auto destroyed = destroyed_title_targets_.extract(destroyed_title_targets_.begin());
            const auto& key = destroyed.key();
            const bool texture_level = destroyed.mapped();
            const auto at = prior_title_targets_.find(key);
            if (at == prior_title_targets_.end()) continue;
            if (!LiveTitleTarget(at->second)) {
                DiscardReleasedBacking(at->second);
                continue;
            }
            const auto binding = at->second.binding;
            if (!texture_level && !materialized_aliases_.contains(key)) {
                // A format without an exact copy-back (a swizzled colour target) cannot be written back as the
                // console holds it; its content goes with the target.
                if (QualifiedCopyBack(binding)) PreserveNativeFramebuffer(binding);
                Host::Backend()->TakeRetainedRenderTargets(std::span(&binding, 1));
            }
            selected_backings_.erase(key);
            materialized_aliases_.erase(key);
            prior_title_targets_.erase(key);
        }
    }

public:
    void ReclaimReleasedTitleBackings() {
        if (!Host::Backend() || !Host::CanJoin() || prior_title_targets_.empty() ||
            !Host::Backend()->SupportsRetainedRenderTargets()) return;
        RetireDestroyedTitleTargets();
        auto at = prior_title_targets_.begin();
        while (at != prior_title_targets_.end()) {
            const auto identity = at->first.allocation;
            DiscardReleasedBacking(at->second);
            if (identity == UINT64_MAX) break;
            at = prior_title_targets_.lower_bound({identity + 1});
        }
    }

    void RestoreNativeHeldFramebuffer(uint32_t resource, bool depth,
                                      std::span<const uint32_t> colors, uint32_t depth_header) {
        if (!resource) return;
        if (resource == depth_header || std::ranges::find(colors, resource) != colors.end()) {
            auto target = CaptureTitleTarget(Host::ReadSurface(resource), depth);
            SelectTitleTargetBacking(target.binding);
            return;
        }
        if (!Host::Framebuffers().DetachedAllocationIdentity(resource, Host::ReadWord(resource + 4))) {
            RebindTitleTarget(resource, depth);
            return;
        }
        auto [at, inserted] = rebound_framebuffers_.try_emplace(resource, depth);
        if (!inserted) {
            if (at->second != depth) throw std::logic_error("Rebound framebuffer changed its role");
            return;
        }
        try {
            auto binding = CapturedHeldFramebuffer(resource, depth);
            SelectTitleTargetBacking(binding);
            if (!Host::Backend() || !retained_targets_.RestoreIfPresent(*Host::Backend(), binding, ReadHeldGuestDepth))
                throw std::logic_error("Retained framebuffer could not attach to the replacement renderer");
        } catch (...) {
            rebound_framebuffers_.erase(at);
            throw;
        }
    }

    void RestoreMaterializedColor(uint32_t resource,
                                  std::span<const uint32_t> colors, uint32_t depth_header) {
        if (!resource || materialized_aliases_.empty()) return;
        const auto data = mem::VirtualFromPhysical(Host::ReadWord(resource + 4));
        if (std::ranges::any_of(materialized_aliases_, [&](const auto& key) {
                return !key.depth && key.address == data;
            })) RestoreNativeHeldFramebuffer(resource, false, colors, depth_header);
    }

    void TrackInlineTarget(gpu::Surface surface, bool depth) {
        // Raw target changes observe the physical allocation independently of the
        // original CPU binding and its SetRenderTarget reference counts.
        if (!surface.header)
            surface.format = (uint32_t(surface.storage.image.layout_token) & 255u) << 8;
        auto tracked = CaptureTitleTarget(surface, depth);
        const auto key = BackingKey(tracked.binding);
        auto [at, inserted] = prior_title_targets_.try_emplace(key, std::move(tracked));
        try {
            SelectTitleTargetBacking(at->second.binding);
        } catch (...) {
            if (inserted) prior_title_targets_.erase(at);
            throw;
        }
    }

    void PreserveAfterIdle(std::span<const uint32_t> colors, uint32_t depth_header) {
        RetireDestroyedTitleTargets();
        std::vector<std::pair<uint32_t, bool>> held;
        held.reserve(title_targets_.size() + rebound_framebuffers_.size() + colors.size() + 1);
        for (const auto header : colors)
            if ((Host::ReadWord(header) & kExternalSurfaceReferences) > 1) held.emplace_back(header, false);
        if (depth_header && (Host::ReadWord(depth_header) & kExternalSurfaceReferences) > 1) held.emplace_back(depth_header, true);
        for (const auto& [header, depth] : rebound_framebuffers_)
            if (Host::ReadWord(header) & kExternalSurfaceReferences) held.emplace_back(header, depth);
        Host::Framebuffers().DetachAfterIdle(colors, depth_header, Host::ReadWord);
        std::set<RetainedBackingKey> copied;
        std::vector<gpu::RetainedTargetBinding> keep;
        keep.reserve(held.size() + title_targets_.size());
        const auto preserve = [&](const gpu::RetainedTargetBinding& binding, bool retain) {
            const auto key = BackingKey(binding);
            if (materialized_aliases_.contains(key)) return;
            if (copied.insert(key).second) {
                if (!QualifiedCopyBack(binding))
                    throw std::logic_error("Held target has an unqualified Xbox copy-back format");
                PreserveNativeFramebuffer(binding);
            }
            if (retain) keep.push_back(binding);
        };
        for (const auto& [header, depth] : held) preserve(CapturedHeldFramebuffer(header, depth), true);
        for (const auto& [header, tracked] : title_targets_) {
            if (!tracked.used || !(Host::ReadWord(header) & kExternalSurfaceReferences) || !LiveTitleTarget(tracked)) continue;
            const bool current = SameTitleTarget(tracked, Host::ReadSurface(header), tracked.binding.depth);
            if (!current) retained_targets_.Forget(header);
            preserve(tracked.binding, current);
        }
        for (const auto& [key, tracked] : prior_title_targets_) {
            if (LiveTitleTarget(tracked)) preserve(tracked.binding, false);
        }
        if (!keep.empty() && Host::Backend()->SupportsRetainedRenderTargets())
            retained_targets_.Remember(*Host::Backend(), keep);
        rebound_framebuffers_.clear();

    }

    void FinishRetirement() {
        selected_backings_.clear();
        materialized_aliases_.clear();
        exact_color_allocations_.clear();
        prior_title_targets_.clear();
        destroyed_title_targets_.clear();
        std::erase_if(title_targets_, [&](const auto& entry) {
            const auto& [header, tracked] = entry;
            if (LiveTitleTarget(tracked) && SameTitleTarget(tracked, Host::ReadSurface(header), tracked.binding.depth)) return false;
            retained_targets_.Forget(header);
            return true;
        });
        for (auto& [header, tracked] : title_targets_) tracked.used = false;
    }

    template<class DestroyOriginal, class Unregister, class ReturnToGuest>
    void DestroyResource(uint32_t resource, bool published, DestroyOriginal destroy_original,
                         Unregister unregister, ReturnToGuest return_to_guest) {
        // The actual resource destructor still decides whether it owns the pixels.
        // Stage a backing pin before invoking it, including recursive parent
        // release, and retain that pin on a worker or guest failure.
        std::optional<RetainedBackingKey> previous;
        bool title_destroyed = false;
        // A surface with a parent is a level of a texture, which keeps its pixels.
        const uint32_t common = Host::ReadWord(resource);
        const bool texture_level = (common & 0x70000) == 0x50000 && Host::ReadWord(resource + 0x14);
        auto title_target = title_targets_.extract(resource);
        if (title_target && title_target.mapped().used && Host::Backend() && published) {
            previous = BackingKey(title_target.mapped().binding);
            title_destroyed = true;
            try {
                prior_title_targets_.try_emplace(*previous, std::move(title_target.mapped()));
            } catch (...) {
                title_targets_.insert(std::move(title_target));
                throw;
            }
        } else if (Host::Backend() && published) {
            const auto rebound = rebound_framebuffers_.find(resource);
            if (rebound != rebound_framebuffers_.end()) {
                auto pinned = CaptureTitleTarget(Host::ReadSurface(resource), rebound->second);
                previous = BackingKey(pinned.binding);
                prior_title_targets_.try_emplace(*previous, std::move(pinned));
            }
        }
        const bool device_owned = Host::Framebuffers().Destroy(resource, Host::ReadWord, unregister);
        if (!device_owned) {
            destroy_original();
        } else {
            rebound_framebuffers_.erase(resource);
            return_to_guest();
        }
        retained_targets_.Forget(resource);
        if (!previous) return;
        if (title_destroyed && !device_owned) destroyed_title_targets_.insert_or_assign(*previous, texture_level);
        if (!Host::CanJoin()) return;
        if (destroyed_title_targets_.contains(*previous)) {
            RetireDestroyedTitleTargets();
        } else {
            const auto at = prior_title_targets_.find(*previous);
            if (at != prior_title_targets_.end()) DiscardReleasedBacking(at->second);
        }
    }
};

} // namespace temp_recomp
