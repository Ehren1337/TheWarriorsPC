// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// The original library owns the buffer, its settings, and all listener-list
// references. The GP mixer replaces the physical voice and its register writes.
// A voice is either a mix-input bus or a mono 3D buffer with native samples.
struct GpSpatial3925 {
    uint32_t record = 0;
    uint32_t settings = 0;
    int32_t doppler = 0;
    temp_recomp::AudioHrir3925 response;
    temp_recomp::AudioHrirHistory3925 history;
    std::array<float, 5> gains{};
};

struct GpSpatialConstruction {
    uint32_t buffer;
    uint32_t record = 0;
};
thread_local GpSpatialConstruction* g_spatial_constructor = nullptr;

int32_t SpatialDoppler(const Voice& voice) {
    return voice.spatial ? voice.spatial->doppler : 0;
}

bool MixGpSpatial(Voice& voice, temp_recomp::AudioGpMixBlock& out, uint32_t frames, const float* input) {
    using namespace temp_recomp::audio_voice_detail;
    if (!voice.spatial) return false;
    auto& spatial = *voice.spatial;
    std::array<float, temp_recomp::kAudioGpFrameSamples> samples{};
    if (!IsMixInput(voice)) {
        if (frames > samples.size()) throw std::invalid_argument("Oversized 3D audio block");
        constexpr auto buffer = VoiceInput::Buffer;
        if (voice.tag == 0x69)
            RenderVoiceInput<buffer, true, DirectSoundMixAccess>(voice, &out, frames, nullptr, samples.data());
        else
            RenderVoiceInput<buffer, false, DirectSoundMixAccess>(voice, &out, frames, nullptr, samples.data());
        input = samples.data();
    }
    // Device start programs the four HRTF lanes in this order. The fifth
    // mix-bin send is the unfiltered mono input to the effects program.
    for (uint32_t i = 0; i < frames; ++i) {
        const float mono = input ? input[i] : 0.0f;
        const auto ears = spatial.history.Filter(mono, spatial.response);
        out.bins[6][i] += ears[0] * spatial.gains[0];
        out.bins[8][i] += ears[0] * spatial.gains[1];
        out.bins[7][i] += ears[1] * spatial.gains[2];
        out.bins[9][i] += ears[1] * spatial.gains[3];
        out.bins[10][i] += mono * spatial.gains[4] * 0.5f;
    }
    return true;
}

void RefreshGpSpatialGains(X86Context& ctx, GpSpatial3925& spatial) {
    constexpr auto abi = hle::Make({hle::ecx, hle::stack});
    const auto scratch = g_gp_listener->spatial_transfer.address;
    hle::Call(ctx, SYM(TEMP_DSoundSpatialPackGains), abi, {spatial.record, scratch});
    const std::array packed{R32(scratch), R32(scratch + 12), R32(scratch + 24)};
    const auto attenuation = temp_recomp::UnpackAudioSpatialGains3925(packed);
    for (size_t i = 0; i < spatial.gains.size(); ++i)
        spatial.gains[i] = temp_recomp::AudioAttenuationGain(attenuation[i]);
}

// The original gain packer reads the overall gain from the voice's settings.
void PublishGpSpatialVolume(X86Context& ctx, Voice& voice) {
    if (!voice.spatial) return;
    W32(voice.spatial->settings + 0x18, uint32_t(voice.volume_mb) - voice.headroom_mb);
    W32(voice.spatial->settings + 0x1c, voice.headroom_mb);
    if (voice.playing) RefreshGpSpatialGains(ctx, *voice.spatial);
}

void PublishGpSpatial(X86Context& ctx, Voice& voice, uint32_t flags) {
    auto& spatial = *voice.spatial;
    const uint32_t dirty_at = spatial.record + XDK_DSound_SpatialDirty;
    const uint32_t dirty = R32(dirty_at) | flags;
    if (!voice.playing) {
        W32(dirty_at, dirty);
        return;
    }
    if (!dirty) return;
    constexpr auto calculate_abi = hle::Make({hle::ecx, hle::stack});
    hle::Call(ctx, SYM(TEMP_DSoundSpatialCalculate), calculate_abi, {spatial.record, dirty});
    if (dirty & 2) {
        const auto scratch = g_gp_listener->spatial_transfer.address;
        const auto speaker = R32(g_gp_listener->settings.address + 8);
        const uint32_t surround = (speaker & 0xffffu) == 2 || (speaker & 0x80010000u) == 0x10000;
        const auto azimuth = R32(spatial.record + XDK_DSound_SpatialAzimuth);
        const auto elevation = R32(spatial.record + XDK_DSound_SpatialElevation);
        W32(scratch, 0);
        W32(scratch + 4, 0);
        const uint32_t args[]{azimuth, elevation, surround, scratch, scratch + 4};
        kernel::CallGuest(ctx, SYM(TEMP_DSoundSpatialSelectHrir), args, std::size(args));
        const auto left = R32(scratch), right = R32(scratch + 4);
        mem::BackingLease lease;
        if (!left || !right || !lease.Contains(left, 32) || !lease.Contains(right, 32))
            throw std::invalid_argument("Original 3925 spatial selector did not return two coefficient rows");
        spatial.response = temp_recomp::AudioHrir3925::FromTables(
            std::span<const uint8_t, 32>(static_cast<const uint8_t*>(HostPtr(left)), 32),
            std::span<const uint8_t, 32>(static_cast<const uint8_t*>(HostPtr(right)), 32),
            std::bit_cast<float>(azimuth) < 0.0f);
    }
    if (dirty & 0xb4) RefreshGpSpatialGains(ctx, spatial);
    if (dirty & 0x40) {
        constexpr auto doppler_abi = hle::Make({hle::ecx});
        spatial.doppler = int32_t(hle::Call(ctx, SYM(TEMP_DSoundSpatialDopplerPitch), doppler_abi, {spatial.record}));
    }
    W32(dirty_at, 0);
}

void StartGpSpatial(X86Context& ctx, Voice& voice) {
    if (voice.playing) return;
    // The 3D bins reach the speakers only through an effects program.
    if (!g_gp_session) throw std::runtime_error("Older 3D audio playback needs a loaded effects image");
    voice.spatial->history = {};
    voice.playing = true;
    try { PublishGpSpatial(ctx, voice, 0xff); }
    catch (...) { voice.playing = false; throw; }
    LOG_FIRST(4, "dsound: native spatial %s published position and speaker gains",
              IsMixInput(voice) ? "mix-input" : "buffer");
}
