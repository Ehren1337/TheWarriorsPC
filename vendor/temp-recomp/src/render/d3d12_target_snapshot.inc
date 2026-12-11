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
// Carried forward from the project's bundled runtime/gpu/d3d12_target_snapshot.inc.
// Bind exact target copies to the renderer's ordered command list and fences.
size_t D3D12Backend::TargetTransferBytes(const temp_recomp::TargetSnapshotDescription& description) const {
    if (!SupportsTargetSnapshots()) throw std::logic_error("Exact target byte query unavailable");
    const auto resource = Texture2DDesc(temp_recomp::D3D12SnapshotFormat(description.format),
                                        description.width, description.height);
    return temp_recomp::D3D12TargetTransfer(*dev_.Get(), resource, description,
                                           temp_recomp::TargetSnapshot::DefaultLimit, SIZE_MAX).Bytes();
}
std::shared_ptr<const temp_recomp::TargetSnapshot> D3D12Backend::ExportTarget(const Surface&s,bool depth,size_t limit){
    device_work_dirty_=true;
    if(!SupportsTargetSnapshots())throw std::logic_error("Exact native target export unavailable");ValidateNativeSurface(s,true,depth);
    auto* t = FindTarget(s, depth);
    if (!t) throw RenderTargetNotResident{};
    return ExportTargetPlanes(*t, limit);
}

std::shared_ptr<const temp_recomp::TargetSnapshot> D3D12Backend::ExportTargetPlanes(Target& target, size_t limit) {
    if (target.range != 1) throw std::invalid_argument("Exact target export requires an unscaled-range GPU target");
    const auto resource = target.res->GetDesc();
    const temp_recomp::TargetSnapshotDescription description{
        target.gw, target.gh, target.w, target.h, target.dx, temp_recomp::D3D12SnapshotFormat(resource.Format)};
    const temp_recomp::D3D12TargetTransfer transfer(*dev_.Get(), resource, description, limit, limit);
    auto readback = transfer.AllocateReadback(*dev_.Get());
    CurrentFrame().garbage.push_back(readback);
    const auto previous = target.state;
    device_work_dirty_ = true;
    Transition(target.res.Get(), target.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transfer.RecordReadback(*List(), *target.res.Get(), *readback.Get());
    Transition(target.res.Get(), target.state, previous);
    Flush();
    return transfer.ReadCompleted(std::move(readback));
}
void D3D12Backend::ImportTarget(const Surface&s,std::shared_ptr<const temp_recomp::TargetSnapshot>snapshot,size_t limit){
    device_work_dirty_=true;
    if(!SupportsTargetSnapshots())throw std::logic_error("Exact target import requires a GPU-only native consumer");
    if(!snapshot)throw std::invalid_argument("Missing exact target snapshot");
    const auto& d = snapshot->Description();
    const bool depth = temp_recomp::IsDepthSnapshot(d.format);
    if (depth && DepthStorage(s) != temp_recomp::D3D12SnapshotFormat(d.format))
        throw std::invalid_argument("Exact depth snapshot kind differs from its binding");
    ValidateNativeSurface(s,true,depth);if(!SurfaceDescribed(s.native)||SurfaceStorageBound(s.storage)||SurfaceMirrorBound(s.storage)||s.native.width!=d.logical_width||s.native.height!=d.logical_height)throw std::invalid_argument("Exact target snapshot binding differs");
    Target shape;shape.depth=depth;shape.gw=s.native.width;shape.gh=s.native.height;const auto gw=IsFrameTarget(shape)?WidenedGuestWidth():shape.gw;
    shape.dx=(gw-shape.gw)/2.f;shape.w=std::max(1u,uint32_t(std::lround(gw*scale_)));shape.h=std::max(1u,uint32_t(std::lround(shape.gh*scale_)));shape.fmt=depth?DXGI_FORMAT_B8G8R8A8_UNORM:temp_recomp::D3D12SnapshotFormat(d.format);
    if(shape.w!=d.width||shape.h!=d.height||shape.dx!=d.offset_x)throw std::invalid_argument("Exact target snapshot render policy differs;resampling is unavailable");
    auto resource=Texture2DDesc(temp_recomp::D3D12SnapshotFormat(d.format),d.width,d.height);resource.Flags=depth?D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL:D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    const temp_recomp::D3D12TargetTransfer transfer(*dev_.Get(), resource, d, limit, limit);
    auto slot=FindTargetSlot(s,depth,0);
    if(slot.it!=targets_.end()&&(!slot.sized||slot.it->second.res->GetDesc().Format!=resource.Format||slot.it->second.w!=d.width||slot.it->second.h!=d.height||slot.it->second.captured_memory.data||slot.it->second.memory_source||slot.it->second.range!=1))throw std::invalid_argument("Existing exact target storage differs");
    device_work_dirty_=true; // The exact import records GPU copies even without a draw.
    auto allocation=Upload(transfer.Bytes(),D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    transfer.Stage({allocation.cpu, transfer.Bytes()}, *snapshot);
    Target* target = nullptr;
    if (slot.it != targets_.end()) {
        target = &slot.it->second;
    } else {
        if (!CreateTargetResource(shape, s)) throw std::runtime_error("Exact target allocation failed");
        shape.data = s.native.identity;
        shape.bytes = depth ? shape.gw * shape.gh * 4 : GuestPitch(shape.gw) * shape.gh;
        shape.native_memory = true;
        shape.epoch = shape.sig = 0;
        const auto [at, inserted] = InsertTarget(slot.key, std::move(shape));
        if (!inserted) throw std::logic_error("Exact render target already exists");
        try {
            if (!CreateTargetView(at->second)) throw std::runtime_error("Exact target view allocation failed");
        } catch (...) {
            EraseTarget(at);
            throw;
        }
        ++g_perf.targets;
        target = &at->second;
    }
    const auto previous=target->state;Transition(target->res.Get(),target->state,D3D12_RESOURCE_STATE_COPY_DEST);
    transfer.RecordUpload(*List(), *target->res.Get(), *allocation.res, allocation.off);
    Transition(target->res.Get(),target->state,previous);target->drawn=true;target_usage_.Record(target->data,target->depth,frame_);bound_rt_=bound_ds_=nullptr;
    // Explicit diagnostic setup transfer. Retire aligned staging before the
    // next import: many thin depth planes must not accumulate padded spills.
    Flush();
}
