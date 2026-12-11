// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Included inside the DirectSound native mixer namespace.
struct GpGuestBlock {
    uint32_t address = 0;

    GpGuestBlock() = default;
    GpGuestBlock(const GpGuestBlock&) = delete;
    GpGuestBlock& operator=(const GpGuestBlock&) = delete;
    ~GpGuestBlock() {
        if (address) mem::FreeSystem(address);
    }

    uint8_t* Allocate(uint32_t bytes) {
        address = mem::AllocSystem(bytes);
        if (!address) throw std::bad_alloc();
        return static_cast<uint8_t*>(HostPtr(address));
    }
};

struct GpListener3925 {
    GpGuestBlock settings;
    GpGuestBlock listener;
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    GpGuestBlock spatial_transfer;
#endif

    void Construct(X86Context& ctx) {
        constexpr auto this_call = hle::Make({hle::ecx});
        settings.Allocate(XDK_DSound_SettingsBytes);
        listener.Allocate(XDK_DSound_ListenerBytes);
        if (R32(SYM(DSound_ListenerGpOwner)))
            throw std::logic_error("Original 3925 listener has an active GP owner");
        if (hle::Call(ctx, SYM(TEMP_DSoundSettingsConstruct), this_call, {settings.address}) != settings.address ||
            hle::Call(ctx, SYM(TEMP_DSoundListenerConstruct), this_call, {listener.address}) != listener.address ||
            R32(SYM(DSound_ListenerGpOwner)) != listener.address + XDK_DSound_ListenerGpState)
            throw std::logic_error("Original 3925 listener constructor changed its ownership contract");
        W32(listener.address + XDK_DSound_ListenerSettings, settings.address);
    }

    ~GpListener3925() {
        if (listener.address && R32(SYM(DSound_ListenerGpOwner)) == listener.address + XDK_DSound_ListenerGpState)
            W32(SYM(DSound_ListenerGpOwner), 0);
    }
};

std::unique_ptr<GpListener3925> g_gp_listener;
std::condition_variable_any g_gp_progress;

struct GpGuestDecoder {
    X86Context& context;
    GpGuestBlock transfer;
    static constexpr uint32_t kTransferBytes = 0x4000;
    uint8_t* data = transfer.Allocate(kTransferBytes + 8);

    void Transform(std::span<uint8_t> bytes) {
        if (bytes.size() > kTransferBytes) throw std::invalid_argument("GP transform exceeds its transfer buffer");
        std::copy(bytes.begin(), bytes.end(), data);
        const auto result = kernel::CallGuest(context, SYM(TEMP_DSoundGpDecodeProgram),
            {transfer.address + kTransferBytes, transfer.address, uint32_t(bytes.size()), transfer.address, 0});
        if (result) throw std::invalid_argument("The original GP transform rejected the effects image");
        std::copy_n(data, bytes.size(), bytes.begin());
    }

    void KeyTable(std::span<uint8_t> keys) {
        kernel::CallGuest(context, SYM(TEMP_DSoundGpKeyTableInit), {transfer.address + kTransferBytes});
        Transform(keys);
    }

    void Program(std::span<const uint8_t, 8> key, std::span<uint8_t> program) {
        std::copy(key.begin(), key.end(), data + kTransferBytes);
        Transform(program);
    }
};

struct GpSession3925 {
#if defined(TEMP_RECOMP_LEGACY_GP_DIAGNOSTIC)
    HMODULE module = nullptr;
    const TempAudioGpProvider* provider = nullptr;
    void* reference_processor = nullptr;
#endif
    GpGuestBlock scratch;
    GpGuestBlock descriptor;
    std::optional<temp_recomp::AudioGpEffects3925> effects;
    std::unique_ptr<temp_recomp::AudioGpProcessor> processor;
    std::array<uint32_t, 2> effect_locations{UINT32_MAX, UINT32_MAX};
    unsigned first_report = 0;

#if defined(TEMP_RECOMP_LEGACY_GP_DIAGNOSTIC)
    ~GpSession3925() {
        if (reference_processor) provider->destroy(reference_processor);
        if (module) FreeLibrary(module);
    }

    bool OpenReference() {
        wchar_t path[4096];
        const auto size = GetEnvironmentVariableW(L"TEMP_RECOMP_GP_REFERENCE", path, std::size(path));
        if (!size) return false;
        if (size >= std::size(path) || !std::filesystem::path(path).is_absolute())
            throw std::runtime_error("GP diagnostics require an explicit absolute reference provider path");
        module = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) throw std::runtime_error("The GP reference library could not be loaded");
        const auto entry = reinterpret_cast<TempAudioGpEntry>(GetProcAddress(module, "TempRecompGpProvider"));
        provider = entry ? entry() : nullptr;
        if (!provider || provider->version != TEMP_AUDIO_GP_ABI || !provider->create || !provider->destroy ||
            !provider->run_block || !provider->read_x || !provider->write_x)
            throw std::runtime_error("The GP reference provider has an incompatible ABI");
        return true;
    }
#endif

    const char* ProcessorName() const noexcept {
#if defined(TEMP_RECOMP_LEGACY_GP_DIAGNOSTIC)
        if (reference_processor) return "GP reference";
#endif
        return "standalone GP";
    }

    void StartProcessor() {
        auto storage = effects->Scratch();
#if defined(TEMP_RECOMP_LEGACY_GP_DIAGNOSTIC)
        if (OpenReference()) {
            reference_processor = provider->create(storage.data(), storage.size());
            if (!reference_processor) throw std::runtime_error("The GP reference did not accept the effects image");
            return;
        }
#endif
        std::vector<uint8_t> bootstrap(storage.size());
        std::copy_n(storage.begin(), 0x800, bootstrap.begin());
        processor = std::make_unique<temp_recomp::AudioGpProcessor>(bootstrap);
        const temp_recomp::AudioGpMixBlock::Words silent{};
        temp_recomp::AudioGpProcessor::Output output;
        for (unsigned i = 0; i < 4; ++i) RunBlock(silent, output);
        processor->BindScratch(storage);
        if (!effects->CommandPending()) throw std::logic_error("GP effects image has no initial load command");
        RunBlock(silent, output);
        if (effects->CommandPending()) throw std::runtime_error("Standalone GP left the effects load command pending");
    }

    bool ReadParameters(uint32_t offset, std::span<uint8_t> bytes) const {
#if defined(TEMP_RECOMP_LEGACY_GP_DIAGNOSTIC)
        if (reference_processor) return provider->read_x(reference_processor, offset, bytes.data(), bytes.size()) != 0;
#endif
        return processor->ReadXBytes(offset, bytes);
    }

    bool WriteParameters(uint32_t offset, std::span<const uint8_t> bytes) {
#if defined(TEMP_RECOMP_LEGACY_GP_DIAGNOSTIC)
        if (reference_processor) return provider->write_x(reference_processor, offset, bytes.data(), bytes.size()) != 0;
#endif
        return processor->WriteXBytes(offset, bytes);
    }

    void RunBlock(const temp_recomp::AudioGpMixBlock::Words& words, temp_recomp::AudioGpProcessor::Output& samples) {
#if defined(TEMP_RECOMP_LEGACY_GP_DIAGNOSTIC)
        if (reference_processor) {
            static_assert(sizeof(words) == sizeof(uint32_t) * TEMP_AUDIO_GP_BINS * TEMP_AUDIO_GP_FRAMES);
            static_assert(temp_recomp::kAudioGpOutputWords == TEMP_AUDIO_GP_SPEAKERS * TEMP_AUDIO_GP_FRAMES);
            if (!provider->run_block(reference_processor, words.front().data(), samples.data()))
                throw std::runtime_error("The GP reference failed to finish a live block");
            return;
        }
#endif
        try {
            processor->RunBlock(words, samples);
        } catch (const std::exception& error) {
            LOGE("dsound: standalone GP stopped at program position %04x: %s", processor->Position(), error.what());
            throw;
        }
    }

    void Render(float* out, uint32_t frames) {
        constexpr unsigned block_frames = temp_recomp::kAudioGpFrameSamples;
        constexpr unsigned speakers = temp_recomp::kAudioGpSpeakerCount;
        static_assert(audio::kOutputBlockFrames % block_frames == 0);
        if (frames % block_frames) throw std::invalid_argument("Native audio must request whole GP blocks");
        const bool command_waiting = effects->CommandPending();
        uint32_t audible_words = 0;
        for (uint32_t frame = 0; frame < frames; frame += block_frames) {
            temp_recomp::AudioGpMixBlock mix;
            temp_recomp::MixAudioGpVoices<DirectSoundMixAccess>(g_voices, mix, g_route_edges != 0);
            temp_recomp::AudioGpMixBlock::Words words;
            mix.Encode(words);
            temp_recomp::AudioGpProcessor::Output samples;
            RunBlock(words, samples);
            audible_words += temp_recomp::InterleaveAudioGpSpeakers(samples,
                std::span<float, temp_recomp::kAudioGpOutputWords>(out + frame * speakers, samples.size()));
        }
        if (!first_report && audible_words) {
            first_report = audible_words;
            LOGI("dsound: %s returned live nonzero 5.1 output (%u samples)", ProcessorName(), audible_words);
        }
        if (command_waiting && !effects->CommandPending()) g_gp_progress.notify_all();
    }
};

std::unique_ptr<GpSession3925> g_gp_session;

template<class Args>
uint32_t InstallGpImage3925(X86Context& ctx, const Args& a) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (a[0] != g_ds || !g_ds || !g_gp_listener || a[2] < 0x820 || a[2] > 0xc000) {
        LOGE("dsound: GP image rejected for device %08x, native owner %08x, image size %u", a[0], g_ds, a[2]);
        return 0x80070057u;
    }
    try {
        auto next = std::make_unique<GpSession3925>();
        std::vector<uint8_t> image;
        std::array<uint8_t, XDK_DSound_GpBootstrapBytes> boot;
        {
            mem::BackingLease lease;
            if (!lease.Contains(a[1], a[2]) || !lease.Contains(SYM(DSound_GpBootstrap), uint32_t(boot.size())) ||
                (a[3] && !lease.Contains(a[3], 8)) || (a[4] && !lease.Contains(a[4], 4))) {
                LOGE("dsound: GP image input, bootstrap, or output range is unmapped (%08x, %08x, %08x, %08x)",
                     a[1], SYM(DSound_GpBootstrap), a[3], a[4]);
                return 0x80070057u;
            }
            const auto* input = static_cast<const uint8_t*>(HostPtr(a[1]));
            image.assign(input, input + a[2]);
            std::memcpy(boot.data(), HostPtr(SYM(DSound_GpBootstrap)), boot.size());
            if (a[3]) next->effect_locations = {R32(a[3]), R32(a[3] + 4)};
        }
        GpGuestDecoder decode{ctx};
        next->effects.emplace(temp_recomp::AudioGpEffects3925::PrepareIn(boot, image, decode, [&](uint32_t bytes) {
            auto* out = next->scratch.Allocate(bytes);
            return std::pair(next->scratch.address, std::span<uint8_t>(out, bytes));
        }));
        const auto descriptor = next->effects->Descriptor();
        std::copy(descriptor.begin(), descriptor.end(), next->descriptor.Allocate(uint32_t(descriptor.size())));
        const auto scratch = next->effects->Scratch();
        next->StartProcessor();
        if (a[4]) {
            mem::BackingLease lease;
            if (!lease.Contains(a[4], 4)) return 0x80070057u;
            W32(a[4], next->descriptor.address);
        }
        LOGI("dsound: %s loaded %u effects in %zu scratch bytes, locations %u and %u", next->ProcessorName(),
             R32(next->descriptor.address), scratch.size(), next->effect_locations[0], next->effect_locations[1]);
        W32(g_gp_listener->settings.address + 12, next->effect_locations[0]);
        W32(g_gp_listener->settings.address + 16, next->effect_locations[1]);
        W32(g_gp_listener->listener.address + XDK_DSound_ListenerGp, next->scratch.address);
        g_gp_session = std::move(next);
        g_gp_progress.notify_all();
        return 0;
    } catch (const std::bad_alloc&) {
        return 0x8007000eu;
    } catch (const std::exception& error) {
        LOGE("dsound: GP image initialization failed: %s", error.what());
        return 0x80004005u;
    }
}

GpSession3925* FindGpSession(uint32_t owner) {
    return g_gp_session && g_gp_session->scratch.address == owner ? g_gp_session.get() : nullptr;
}

bool WaitForGpCommand(std::unique_lock<std::recursive_mutex>& lock, uint32_t owner) {
    using namespace std::chrono_literals;
    const bool ready = g_gp_progress.wait_for(lock, 100ms, [&] {
        auto* active = FindGpSession(owner);
        return !active || !active->effects->CommandPending();
    });
    return ready && FindGpSession(owner);
}
