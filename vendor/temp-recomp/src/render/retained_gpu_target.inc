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
// Carried forward from the project's bundled runtime/gpu/retained_gpu_target.inc.
void D3D12Backend::DiscardRenderTargetBacking(uint32_t first, uint32_t bytes) {
    if (!SupportsHostSurfaceTargets() || native_recording_ || cap_ || !bytes ||
        uint64_t(first) + bytes > (UINT64_C(1) << 32))
        throw std::logic_error("Invalid released native target backing");
    const auto contains = [&](uint32_t address) {
        return address >= first && address - first < bytes;
    };
    std::lock_guard lock(late_lock_);
    const size_t views = std::ranges::count_if(targets_, [&](const auto& entry) { return contains(entry.second.data); });
    const size_t late = std::ranges::count_if(late_, [&](const auto& entry) { return contains(entry.first); });
    if (!views && !late) return;

    auto& garbage = CurrentFrame().garbage;
    garbage.reserve(garbage.size() + 2 * views + late * (kFrames + 1));
    for (auto at = targets_.begin(); at != targets_.end();) {
        if (!contains(at->second.data)) {
            ++at;
            continue;
        }
        if (draw_rt_ == &at->second) draw_rt_ = nullptr;
        if (draw_ds_ == &at->second) draw_ds_ = nullptr;
        ReleaseTarget(at++);
    }
    for (auto at = late_.begin(); at != late_.end();) {
        if (!contains(at->first)) {
            ++at;
            continue;
        }
        auto& result = at->second;
        for (auto& buffer : result.rb)
            if (buffer) garbage.push_back(std::move(buffer));
        if (result.down) garbage.push_back(std::move(result.down));
        at = late_.erase(at);
    }
}

D3D12Backend::CopySource D3D12Backend::PrepareAliasedColorCopy(Target& target) {
    if (target.depth || target.range != 1 || target.fmt != kBgra)
        throw std::invalid_argument("Exact Xbox alias requires a native BGRA target");
    if (target.w == target.gw && target.h == target.gh && target.dx == 0) {
        Transition(target.res.Get(), target.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        return {target.res.Get(), nullptr};
    }

    RetainedGpuTarget source;
    source.resource = target.res;
    source.width = target.w;
    source.height = target.h;
    source.x_offset = target.dx;
    source.format = target.fmt;
    source.state = target.state;

    Target projected;
    projected.w = projected.gw = target.gw;
    projected.h = projected.gh = target.gh;
    projected.fmt = kBgra;
    projected.res = TryShareLateProjection(target);
    if (projected.res) {
        projected.state = D3D12_RESOURCE_STATE_COPY_SOURCE;
    } else {
        projected.state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        auto desc = Texture2DDesc(kBgra, projected.w, projected.h);
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(dev_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            projected.state, nullptr, IID_PPV_ARGS(&projected.res))))
            throw std::runtime_error("Exact Xbox alias projection allocation failed");
    }
    if (!CreateTargetView(projected, false))
        throw std::runtime_error("Exact Xbox alias projection allocation failed");
    try {
        // Record the centre projection before readback. The frame retains both
        // textures through completion even if readback setup fails.
        ReprojectRetainedTarget(source, projected, {}, false);
    } catch (...) {
        target.state = source.state;
        target_views_.Return(false, projected.view);
        throw;
    }
    target.state = source.state;
    target_views_.Return(false, projected.view);
    Transition(projected.res.Get(), projected.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    auto* resource = projected.res.Get();
    return {resource, std::move(projected.res)};
}

// Inside the native D3D12 backend namespace. Take runs on an exclusively
// owned backend. Its real GPU fence retires all earlier uses of each resource.
std::vector<RetainedRenderTargetPtr> D3D12Backend::TakeRetainedRenderTargets(std::span<const RetainedTargetBinding> retained) {
    if (!SupportsRetainedRenderTargets() || native_recording_ || cap_)
        throw std::logic_error("Retained GPU target transfer requires an unrecorded native backend");
    using Iterator = decltype(targets_)::iterator;
    std::vector<Iterator> sources;
    sources.reserve(retained.size());
    std::vector<uint64_t> keys;
    keys.reserve(retained.size());
    std::vector<RetainedRenderTargetPtr> transfers(retained.size());
    bool has_gpu_targets = false;
    for (const auto& binding : retained) {
        ValidateNativeSurface(binding.surface, SupportsHostSurfaceTargets(), binding.depth);
        if (!binding.allocation || !SurfaceDescribed(binding.surface.native))
            throw std::invalid_argument("Retained GPU target requires a live physical allocation");
        auto slot = FindTargetSlot(binding.surface, binding.depth, 0);
        if (std::find(keys.begin(), keys.end(), slot.key) != keys.end())
            throw std::invalid_argument("Repeated retained target source");
        keys.push_back(slot.key);
        const auto index = sources.size();
        sources.push_back(slot.it);
        // An untouched surface still has its original backing. It has no
        // native texture to retain and leaves an empty result in this slot.
        if (slot.it == targets_.end()) continue;
        if (!slot.sized || slot.it->second.range != 1 || !slot.it->second.res ||
            (binding.depth && slot.it->second.depth_storage != DepthStorage(binding.surface)))
            throw std::invalid_argument("Retained target source shape changed");
        transfers[index] = std::make_unique<RetainedGpuTarget>();
        has_gpu_targets = true;
    }
    bool has_late_copies;
    {
        std::lock_guard lock(late_lock_);
        has_late_copies = std::ranges::any_of(retained, [&](const auto& binding) {
            return !binding.depth && late_.contains(ReadSurfaceIdentity(binding.surface));
        });
    }
    if (!has_gpu_targets && !has_late_copies) return transfers;
    Flush();
    if (has_late_copies) {
        std::lock_guard lock(late_lock_);
        for (const auto& binding : retained)
            if (!binding.depth) late_.erase(ReadSurfaceIdentity(binding.surface));
    }

    // Each slot was validated before the GPU wait. Move the existing primary
    // texture, not its temporary feedback image, old views or descriptor heaps.
    for (size_t i = 0; i < sources.size(); ++i) {
        if (!transfers[i]) continue;
        auto at = sources[i];
        auto& existing = at->second;
        auto& saved = static_cast<RetainedGpuTarget&>(*transfers[i]);
        saved.resource = std::move(existing.res);
        saved.allocation = retained[i].allocation;
        saved.data = existing.data;
        saved.source_format = retained[i].surface.format;
        saved.source_size = retained[i].surface.size;
        saved.guest_width = existing.gw;
        saved.guest_height = existing.gh;
        saved.width = existing.w;
        saved.height = existing.h;
        saved.bytes = existing.bytes;
        saved.x_offset = existing.dx;
        saved.depth = existing.depth;
        saved.gpu_written = existing.drawn;
        saved.format = existing.fmt;
        saved.state = existing.state;
        saved.epoch = existing.epoch;
        saved.signature = existing.sig;
        saved.previous_read = std::move(existing.read);
        if (bound_rt_ == &existing || bound_ds_ == &existing) bound_rt_ = bound_ds_ = nullptr;
        target_views_.Return(existing.depth, existing.view);
        EraseTarget(at);
    }
    return transfers;
}

bool D3D12Backend::RestoreRetainedRenderTarget(const RetainedTargetBinding& binding, RetainedRenderTargetPtr& owner) {
    if (!SupportsRetainedRenderTargets() || native_recording_ || cap_) return false;
    if (const auto* seed = dynamic_cast<const temp_recomp::GuestAliasTargetSeed*>(owner.get())) {
        if (!binding.allocation) return false;
        if (!binding.depth) {
            const auto& surface = binding.surface;
            const auto& layout = surface.storage.layout;
            const auto format = (surface.format >> 8) & 255u;
            // 32-bit (X|A)8R8G8B8, linear (0x12, 0x1E) or swizzled (0x06, 0x07). Swizzled bytes are unswizzled
            // first: Midnight Club 3 binds a swizzled A8R8G8B8 target over a linear D24S8 buffer of the same size.
            const bool linear = format == 0x12 || format == 0x1e;
            const bool swizzled = format == 0x06 || format == 0x07;
            if ((!linear && !swizzled) || layout.unit_bytes != 4 || layout.block_width != 1 || layout.block_height != 1 ||
                layout.width != surface.native.width || layout.height != surface.native.height ||
                (linear && (layout.order != temp_recomp::CopyLayout::Linear || layout.pitch < uint64_t(layout.width) * 4 ||
                            uint64_t(layout.pitch) * layout.height != seed->bytes.size())) ||
                (swizzled && (layout.order != temp_recomp::CopyLayout::Morton ||
                              temp_recomp::CopyMemoryExtent(layout) != seed->bytes.size())))
                throw std::invalid_argument("Unsupported aliased color seed layout");
            auto slot = FindTargetSlot(surface, false, 0);
            if (slot.it != targets_.end()) return false;

            std::span<const uint8_t> pixels = seed->bytes;
            uint32_t pitch = layout.pitch;
            std::vector<uint8_t> unswizzled;
            if (swizzled) {
                auto rows = layout;
                rows.order = temp_recomp::CopyLayout::Linear;
                rows.pitch = layout.width * 4;
                unswizzled.resize(size_t(rows.pitch) * layout.height);
                if (!temp_recomp::CopySurfacePixels({layout, seed->bytes}, {rows, unswizzled}, {}))
                    throw std::runtime_error("Aliased color seed could not be unswizzled");
                pixels = unswizzled;
                pitch = rows.pitch;
            }
            RetainedGpuTarget source;
            auto& uploads = CurrentFrame().garbage;
            uploads.reserve(uploads.size() + 1);
            source.resource = CreatePixelTexture(pixels, pitch, layout.width, layout.height);
            if (!source.resource) throw std::runtime_error("Aliased color seed upload failed");
            uploads.push_back(source.resource);
            source.width = layout.width;
            source.height = layout.height;
            source.format = kBgra;
            source.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            auto* target = EnsureTarget(surface, false);
            if (!target) throw std::runtime_error("Aliased color target allocation failed");
            try {
                ReprojectRetainedTarget(source, *target, binding);
            } catch (...) {
                ReleaseTarget(targets_.find(slot.key));
                throw;
            }
            owner.reset();
            return true;
        }
        const auto slot = FindTargetSlot(binding.surface, true, 0);
        Target shape;
        shape.depth = true;
        shape.gw = slot.gw;
        shape.gh = slot.gh;
        SetTargetDimensions(shape, scale_);
        const auto& layout = binding.surface.storage.layout;
        constexpr auto limit = temp_recomp::TargetSnapshot::DefaultLimit;
        const uint32_t format = (binding.surface.format >> 8) & 255;
        auto snapshot = temp_recomp::SeedDepthSnapshot({layout,seed->bytes}, format,
            shape.w, shape.h, uint32_t(shape.dx * 2), limit);
        auto native = binding.surface;
        native.storage = {};
        native.storage.depth_format = NativeDepthFormat(DepthStorage(binding.surface));
        ImportTarget(native, std::move(snapshot), limit);
        owner.reset();
        return true;
    }
    auto* parsed = dynamic_cast<RetainedGpuTarget*>(owner.get());
    if (!parsed) return false;
    auto& saved = *parsed;
    if (!saved.resource || !binding.allocation || saved.allocation != binding.allocation ||
        !SurfaceDescribed(binding.surface.native) ||
        saved.depth != binding.depth || saved.source_format != binding.surface.format ||
        saved.source_size != binding.surface.size) return false;
    ValidateNativeSurface(binding.surface, SupportsHostSurfaceTargets(), binding.depth);
    auto slot = FindTargetSlot(binding.surface, binding.depth, 0);
    if (slot.it != targets_.end() || slot.data != saved.data ||
        slot.gw != saved.guest_width || slot.gh != saved.guest_height) return false;

    ComPtr<IUnknown> old_device, new_device;
    if (FAILED(saved.resource->GetDevice(IID_PPV_ARGS(&old_device))) || FAILED(dev_.As(&new_device)) ||
        old_device.Get() != new_device.Get()) return false;

    Target target;
    target.gw = slot.gw;
    target.gh = slot.gh;
    target.depth = saved.depth;
    target.fmt = saved.format;
    if (target.depth) {
        target.depth_storage = DepthStorage(binding.surface);
        target.depth_bits = XboxDepthBits(binding.surface);
        if (saved.resource->GetDesc().Format != target.depth_storage) return false;
    }
    SetTargetDimensions(target, scale_);
    const bool reproject = binding.guest_depth || target.w != saved.width ||
                           target.h != saved.height || target.dx != saved.x_offset;
    if (!target_views_.HasRoom(saved.depth)) return false;

    target.data = slot.data;
    target.bytes = saved.bytes;
    target.state = saved.state;
    target.drawn = saved.gpu_written;
    target.epoch = saved.epoch;
    target.sig = saved.signature;
    target.memory_source = surface_memory_source_.get();
    target.native_memory = native_surface_memory_;
    CaptureTargetBacking(target, binding.surface);
    target_usage_.Record(slot.data, binding.depth, frame_);
    auto [at, placed] = InsertTarget(slot.key, std::move(target));
    if (!placed) return false;

    auto& restored = at->second;
    if (reproject) {
        if (!CreateTargetResource(restored, binding.surface)) {
            EraseTarget(at);
            throw std::runtime_error("Retained target reprojection allocation failed");
        }
        if (!CreateTargetView(restored, false)) std::terminate();
        try {
            ReprojectRetainedTarget(saved, restored, binding);
        } catch (...) {
            ReleaseTarget(at);
            throw;
        }
        if (saved.width != restored.w || saved.height != restored.h || saved.x_offset != restored.dx)
            LOGI("Retained %s target reprojected on GPU from %ux%u to %ux%u",
                 restored.depth ? "depth/stencil" : "color", saved.width, saved.height, restored.w, restored.h);
    } else {
        restored.res = std::move(saved.resource);
        // The same-size transfer keeps the original texture and allocates a view.
        if (!CreateTargetView(restored, false)) std::terminate();
    }
    restored.read = std::move(saved.previous_read);
    owner.reset();
    return true;
}
