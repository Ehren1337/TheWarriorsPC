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
// Carried forward from the project's bundled runtime/gpu/d3d12_depth_pack.inc.
// D3D12 adapter for the shared depth packer. Runs on the renderer owner.
bool D3D12Backend::SupportsPackedDepthReadback() const {
    return SupportsTargetSnapshots();
}

temp_recomp::GuestDepthReadback D3D12Backend::ReadMappedFloat16Depth(Target& target) {
    const temp_recomp::TargetSnapshotDescription shape{target.gw, target.gh, target.w, target.h, target.dx,
        temp_recomp::TargetDataFormat::Depth32Float};
    constexpr auto limit = temp_recomp::TargetSnapshot::DefaultLimit;
    const temp_recomp::D3D12TargetTransfer transfer(*dev_.Get(), target.res->GetDesc(), shape, limit, limit);
    auto readback = temp_recomp::D3D12DepthPack::CreateReadback(*dev_.Get(), transfer.Bytes());
    CurrentFrame().garbage.push_back(readback);
    const auto previous = target.state;
    device_work_dirty_ = true;
    Transition(target.res.Get(), target.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    transfer.RecordReadback(*List(), *target.res.Get(), *readback.Get());
    Transition(target.res.Get(), target.state, previous);
    Flush();
    const auto& footprint = transfer.FirstFootprint();
    const D3D12_RANGE readable{static_cast<SIZE_T>(footprint.Offset), transfer.Bytes()};
    return {temp_recomp::D3D12DepthPack::MapCompleted(std::move(readback), readable),
            readable.End - readable.Begin, {}, shape, footprint.Footprint.RowPitch};
}

temp_recomp::GuestDepthReadback D3D12Backend::ReadGuestLinearDepth(const Surface& surface) {
    if (!SupportsTargetSnapshots() || native_recording_)
        throw std::logic_error("Packed depth requires the native unrecorded renderer");
    ValidateNativeSurface(surface, true, true);
    auto* target = FindTarget(surface, true);
    if (!target) return {};
    const auto description = target->res->GetDesc();
    const auto doubled_offset = target->dx * 2;
    if (!target->gw || !target->gh || !target->w || !target->h || target->range != 1 ||
        !(doubled_offset >= 0 && doubled_offset <= 16384) || std::trunc(doubled_offset) != doubled_offset ||
        description.Format != target->depth_storage || description.SampleDesc.Count != 1 ||
        description.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || description.Width != target->w ||
        description.Height != target->h || description.DepthOrArraySize != 1 || description.MipLevels != 1 ||
        target->w > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || target->h > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        throw std::invalid_argument("Unsupported native depth pack geometry");
    const auto format = (surface.format >> 8) & 0xff;
    const bool floating = temp_recomp::IsFloat16Depth(format);
    if (!floating && !temp_recomp::IsFixedDepth(format))
        throw std::invalid_argument("Unsupported native depth pack encoding");
    if (target->depth_storage != (floating ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_R24G8_TYPELESS))
        throw std::invalid_argument("Native depth pack encoding does not match the target");

    using Pack = temp_recomp::D3D12DepthPack;
    const auto encoding = floating ? Pack::Encoding::F16 :
        temp_recomp::IsDepth16(format) ? Pack::Encoding::D16 : Pack::Encoding::D24Stencil8;
    const Pack::Layout layout{target->gw, target->gh, target->w, target->h, uint32_t(doubled_offset), encoding};
    const auto plan = Pack::SelectReadback(*dev_.Get(), layout, temp_recomp::TargetSnapshot::DefaultLimit);
    if (plan.path == Pack::Readback::MappedFloat)
        return ReadMappedFloat16Depth(*target);
    if (plan.path == Pack::Readback::ExactPlanes)
        return {{}, 0, ExportTargetPlanes(*target, temp_recomp::TargetSnapshot::DefaultLimit)};

    depth_pack_.Initialize(dev_.Get(), {kLinearDepthPackCS, sizeof(kLinearDepthPackCS)});
    auto packed = Pack::CreatePacked(*dev_.Get(), plan.bytes);
    auto readback = Pack::CreateReadback(*dev_.Get(), plan.bytes);
    const uint32_t slot = AllocSrvSlots(2);
    Pack::WriteViews(*dev_.Get(), *target->res.Get(), encoding,
                     srv_addresses_.Cpu(slot), srv_addresses_.Cpu(slot + 1));

    // Both buffers stay with the frame if submission or completion fails.
    auto& owners = CurrentFrame().garbage;
    owners.reserve(owners.size() + 2);
    owners.push_back(packed);
    owners.push_back(readback);
    const auto previous = target->state;
    device_work_dirty_ = true;
    Transition(target->res.Get(), target->state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    depth_pack_.Record(List(), layout,
                       srv_addresses_.Gpu(slot), packed->GetGPUVirtualAddress());
    auto packed_state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    Transition(packed.Get(), packed_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    List()->CopyBufferRegion(readback.Get(), 0, packed.Get(), 0, plan.bytes);
    Transition(target->res.Get(), target->state, previous);
    draw_bindings_.Reset(reuse_draw_bindings_ && !ext_);
    Flush();

    const auto bytes = static_cast<SIZE_T>(plan.bytes);
    return {Pack::MapCompleted(std::move(readback), {0, bytes}), bytes, {}};
}
