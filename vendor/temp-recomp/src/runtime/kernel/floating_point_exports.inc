namespace {

thread_local temp_recomp::GuestFloatingPointScopes floating_point_scopes;

bool AccessibleFloatingPointRecord(const uint8_t* start, bool write) {
    const auto limit = reinterpret_cast<uintptr_t>(start) + temp_recomp::GuestFloatingPointScopes::RecordBytes;
    for (auto at = reinterpret_cast<uintptr_t>(start); at < limit;) {
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<void*>(at), &info, sizeof info) != sizeof info ||
            info.State != MEM_COMMIT || (info.Protect & PAGE_GUARD))
            return false;
        switch (info.Protect & 0xff) {
            case PAGE_READWRITE:
            case PAGE_WRITECOPY:
            case PAGE_EXECUTE_READWRITE:
            case PAGE_EXECUTE_WRITECOPY:
                break;
            case PAGE_READONLY:
            case PAGE_EXECUTE_READ:
                if (write) return false;
                break;
            default:
                return false;
        }
        at = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize;
    }
    return true;
}

uint32_t ChangeFloatingPointScope(X86Context& ctx, uint32_t address, bool save) {
    constexpr auto bytes = temp_recomp::GuestFloatingPointScopes::RecordBytes;
    if (!address || uint64_t(address)+bytes > (uint64_t(1)<<32) || (address&3) ||
        !GetOwnedGuestStack(ctx,g_base))
        return kInvalidParameter;

    const auto normalized = [](uint32_t address) {
        const auto canonical = mem::PhysicalFromVirtualInline(address);
        return canonical == address ? address : mem::kContiguousBase | canonical;
    };
    const uint32_t identity = normalized(address);
    const mem::BackingLease lease;
    if (lease.MappingToken().base != g_base ||
        !lease.Contains(address,static_cast<uint32_t>(bytes)) ||
        (mem::PhysicalFromVirtualInline(address) != address && !lease.ObservePhysicalAllocation(address,static_cast<uint32_t>(bytes))))
        return kInvalidParameter;
    auto* const data = static_cast<uint8_t*>(HostPtr(address));
    if (!AccessibleFloatingPointRecord(data,save)) return kAccessDenied;

    const auto irql = G<uint8_t>(ctx.fs_base+0x24);
    std::span<uint8_t,bytes> record(data,bytes);
    const auto result = save ? floating_point_scopes.Open(ctx, identity, irql, record)
                             : floating_point_scopes.Close(ctx, identity, irql, record);
    if (result == temp_recomp::FloatingPointScopeResult::OutOfMemory) return 0xc000009a; // STATUS_INSUFFICIENT_RESOURCES
    return result == temp_recomp::FloatingPointScopeResult::Complete ? kSuccess : kInvalidParameter;
}

} // namespace

KERNEL_EXPORT(139, KeRestoreFloatingPointState, 1) {
    return ChangeFloatingPointScope(ctx, a[0], false);
}

KERNEL_EXPORT(142, KeSaveFloatingPointState, 1) {
    return ChangeFloatingPointScope(ctx, a[0], true);
}