// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// These 3925 internal methods take the processor in ECX and pop their stack
// arguments. The read routine forwards ECX through the effect index lookup.
static constexpr uint32_t kGpXAddress = 0xfe830000;
static constexpr uint32_t kInvalidGpParameter = 0x88780032u;

X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundGpReadParameters));
X86_FUNC(GUEST(TEMP_DSoundGpReadParameters)) {
    std::unique_lock lock(g_lock);
    const auto* active = FindGpSession(ctx.ecx);
    if (!active) {
        lock.unlock();
        GUEST_ORIG(TEMP_DSoundGpReadParameters)(ctx, base);
        return;
    }
    const Args a{ctx};
    mem::BackingLease lease;
    if (a[3] && !lease.Contains(a[2], a[3])) {
        kernel::Return(ctx, kInvalidGpParameter, 4);
        return;
    }
    auto bytes = std::span<uint8_t>(a[3] ? static_cast<uint8_t*>(HostPtr(a[2])) : nullptr, a[3]);
    const bool read = active->effects->ReadParameters(a[0], a[1], bytes, [&](uint32_t address, auto output) {
        return active->ReadParameters(address - kGpXAddress, output);
    });
    kernel::Return(ctx, read ? 0 : kInvalidGpParameter, 4);
}

X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundGpWriteParameters));
X86_FUNC(GUEST(TEMP_DSoundGpWriteParameters)) {
    std::unique_lock lock(g_lock);
    const auto owner = ctx.ecx;
    if (!FindGpSession(owner)) {
        lock.unlock();
        GUEST_ORIG(TEMP_DSoundGpWriteParameters)(ctx, base);
        return;
    }
    const Args a{ctx};
    if (!WaitForGpCommand(lock, owner)) {
        kernel::Return(ctx, 0x80004005u, 5);
        return;
    }
    auto* active = FindGpSession(owner);
    mem::BackingLease lease;
    if (a[3] && !lease.Contains(a[2], a[3])) {
        kernel::Return(ctx, kInvalidGpParameter, 5);
        return;
    }
    auto bytes = std::span<const uint8_t>(a[3] ? static_cast<const uint8_t*>(HostPtr(a[2])) : nullptr, a[3]);
    const bool written = active->effects->WriteParameters(a[0], a[1], bytes, a[4] != 0,
        [&](uint32_t address, auto input) {
            return active->WriteParameters(address - kGpXAddress, input);
        });
    if (written) LOG_FIRST(4, "dsound: GP parameters written to effect %u at %u (%u bytes)", a[0], a[1], a[3]);
    kernel::Return(ctx, written ? 0 : kInvalidGpParameter, 5);
}

X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundGpCommitParameters));
X86_FUNC(GUEST(TEMP_DSoundGpCommitParameters)) {
    using Result = temp_recomp::AudioGpEffects3925::CommitResult;
    std::unique_lock lock(g_lock);
    const auto owner = ctx.ecx;
    if (!FindGpSession(owner)) {
        lock.unlock();
        GUEST_ORIG(TEMP_DSoundGpCommitParameters)(ctx, base);
        return;
    }
    if (!WaitForGpCommand(lock, owner)) throw std::runtime_error("GP did not consume the previous parameter command");
    const Args a{ctx};
    const auto result = FindGpSession(owner)->effects->CommitParameters(a[0], a[1]);
    if (result == Result::Invalid || result == Result::Busy) throw std::runtime_error("Invalid GP parameter commit");
    if (result == Result::Queued) LOG_FIRST(4, "dsound: queued original 3925 GP parameter command");
    kernel::Return(ctx, ctx.eax, 2);
}

X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundListenerCommit));
X86_FUNC(GUEST(TEMP_DSoundListenerCommit)) {
    const auto owner = ctx.ecx;
    GUEST_ORIG(TEMP_DSoundListenerCommit)(ctx, base);
    std::lock_guard lock(g_lock);
    if (!g_gp_listener || g_gp_listener->listener.address != owner) return;
    for (unsigned i = 0; i < 3; ++i) {
        g_listener[i] = GF(owner + XDK_DSound_ListenerPosition + i * 4);
        g_front[i] = GF(owner + XDK_DSound_ListenerFront + i * 4);
        g_top[i] = GF(owner + XDK_DSound_ListenerTop + i * 4);
    }
}

#if TEMP_RECOMP_AUDIO_GP_SPATIAL
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundSpatialAllocate));
X86_FUNC(GUEST(TEMP_DSoundSpatialAllocate)) {
    if (!g_spatial_constructor) {
        GUEST_ORIG(TEMP_DSoundSpatialAllocate)(ctx, base);
        return;
    }
    mem::BackingLease lease;
    const auto record = ctx.ecx;
    if (!lease.Contains(record, XDK_DSound_SpatialVoiceBytes) || g_spatial_constructor->record ||
        R32(record + XDK_DSound_SpatialBuffer) != g_spatial_constructor->buffer)
        throw std::invalid_argument("Original spatial allocation did not expose the expected CPU owner");
    const auto settings = R32(record + XDK_DSound_SpatialSettings);
    if (!settings || !lease.Contains(settings, 0x5c) || R32(settings + 0xc) != 0x2010 ||
        R32(settings + 0x10) != SYM(DSound_MixInputFormat) || R32(settings + 0x20) != 0x7c0)
        throw std::invalid_argument("Unsupported original spatial allocation settings");
    // The native voice owns playback. The source record retains the CPU
    // settings, callbacks and references without acquiring a physical ID.
    g_spatial_constructor->record = record;
    kernel::Return(ctx, 0, 0);
}

X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundSpatialCommit));
X86_FUNC(GUEST(TEMP_DSoundSpatialCommit)) {
    std::unique_lock lock(g_lock);
    const auto record = ctx.ecx;
    Voice* voice = nullptr;
    {
        mem::BackingLease lease;
        if (lease.Contains(record, XDK_DSound_SpatialVoiceBytes)) {
            const auto owner = R32(record + XDK_DSound_SpatialBuffer);
            if (owner && owner <= UINT32_MAX - 28) voice = Find(owner + 28);
        }
    }
    if (!voice || !voice->spatial || voice->spatial->record != record) {
        lock.unlock();
        GUEST_ORIG(TEMP_DSoundSpatialCommit)(ctx, base);
        return;
    }
    PublishGpSpatial(ctx, *voice, Args{ctx}[0]);
    kernel::Return(ctx, ctx.eax, 1);
}
#endif
