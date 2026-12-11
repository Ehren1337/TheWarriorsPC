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
// mixer output through XAudio2
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>
#include <ks.h>
#include <ksmedia.h>

#include <cstdlib>
#include <array>
#include <atomic>
#include <future>
#include <memory>
#include <mutex>
#include <cstring>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <type_traits>

#include "output.h"
#include "../core/log.h"
#include "../frame_pause.h"
#include "../shutdown_state.h"

namespace audio {
namespace {
// Keep the voice alive through a concurrent sample query when output fails.
std::mutex g_sample_voice_mutex;
IXAudio2SourceVoice* g_sample_voice = nullptr;
std::atomic<bool> g_output_failed{false};
std::mutex g_output_mutex;
std::jthread g_output_worker;

class OutputNotifications final : public IXAudio2VoiceCallback, public IXAudio2EngineCallback {
public:
    explicit OutputNotifications(HANDLE wake) : wake_(wake) {}

    uint32_t Completed() const noexcept { return completed_.load(std::memory_order_acquire); }
    HRESULT Error() const noexcept { return error_.load(std::memory_order_acquire); }

    void STDMETHODCALLTYPE OnBufferEnd(void*) noexcept override {
        completed_.fetch_add(1, std::memory_order_release);
        SetEvent(wake_);
    }
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT error) noexcept override { Fail(error); }
    void STDMETHODCALLTYPE OnCriticalError(HRESULT error) noexcept override { Fail(error); }
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) noexcept override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() noexcept override {}
    void STDMETHODCALLTYPE OnStreamEnd() noexcept override {}
    void STDMETHODCALLTYPE OnBufferStart(void*) noexcept override {}
    void STDMETHODCALLTYPE OnLoopEnd(void*) noexcept override {}
    void STDMETHODCALLTYPE OnProcessingPassStart() noexcept override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() noexcept override {}

private:
    void Fail(HRESULT error) noexcept {
        HRESULT expected = S_OK;
        error_.compare_exchange_strong(expected, error, std::memory_order_release, std::memory_order_relaxed);
        g_output_failed.store(true, std::memory_order_release);
        SetEvent(wake_);
    }

    HANDLE wake_;
    std::atomic<uint32_t> completed_{0};
    std::atomic<HRESULT> error_{S_OK};
};
}

uint32_t SampleTime() {
    std::lock_guard lock(g_sample_voice_mutex);
    if(g_output_failed.load(std::memory_order_acquire))
        throw std::runtime_error("Native audio sample clock unavailable: output failed");
    auto* voice = g_sample_voice;
    if(!voice)return 0; // No native samples have played while output initializes.
    XAUDIO2_VOICE_STATE state{};
    voice->GetState(&state,0); // NOSAMPLESPLAYED would leave the needed value unset.
    return uint32_t(state.SamplesPlayed);
}

void StartOutput(std::function<void(float*, uint32_t)> render, SpeakerLayout layout) {
    std::lock_guard lock(g_output_mutex);
    if (temp_recomp::ShutdownRequested()) throw OutputError(uint32_t(HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED)));
    if (g_output_worker.joinable()) {
        if (!g_output_failed.load(std::memory_order_acquire))
            throw OutputError(uint32_t(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)));
        g_output_worker.join();
    }

    std::promise<void> ready;
    auto initialized = ready.get_future();
    auto worker = [render = std::move(render), ready = std::move(ready)](std::stop_token stop, auto format) mutable {
        constexpr bool surround = decltype(format)::value == SpeakerLayout::Surround51;
        constexpr uint16_t channels = surround ? 6 : 2;
        constexpr uint32_t kFrames = kOutputBlockFrames, kQueueDepth = kOutputQueueDepth;
        std::array<float, kQueueDepth * kFrames * channels> buffers{};
        const auto apartment=CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const std::unique_ptr<void, decltype(&CloseHandle)> wake_event(
            CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
        const HANDLE wake = wake_event.get();
        const HRESULT event_status = wake ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        std::stop_callback signal_stop(stop, [wake] { if (wake) SetEvent(wake); });
        OutputNotifications notifications(wake);
        IXAudio2* xa = nullptr;
        IXAudio2MasteringVoice* master = nullptr;
        IXAudio2SourceVoice* voice = nullptr;
        bool registered = false;
        WAVEFORMATEXTENSIBLE wave{};
        auto& wf = wave.Format;
        wf.wFormatTag = surround ? WAVE_FORMAT_EXTENSIBLE : WAVE_FORMAT_IEEE_FLOAT;
        wf.nChannels = channels;
        wf.nSamplesPerSec = kRate;
        wf.wBitsPerSample = 32;
        wf.nBlockAlign = channels * sizeof(float);
        wf.nAvgBytesPerSec = kRate * wf.nBlockAlign;
        if constexpr (surround) {
            wf.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
            wave.Samples.wValidBitsPerSample = wf.wBitsPerSample;
            wave.dwChannelMask = KSAUDIO_SPEAKER_5POINT1;
            wave.SubFormat = GUID{STATIC_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT};
        }
        auto release_output = [&] {
            {
                std::lock_guard lock(g_sample_voice_mutex);
                if (g_sample_voice == voice) g_sample_voice = nullptr;
            }
            // DestroyVoice stops callbacks and PCM reads before the event and
            // the stack-backed buffers go out of scope.
            if (voice) voice->DestroyVoice();
            if (master) master->DestroyVoice();
            if (registered) xa->UnregisterForCallbacks(&notifications);
            if (xa) xa->Release();
            if (SUCCEEDED(apartment)) CoUninitialize();
        };
        auto fail=[&](HRESULT status) {
            g_output_failed.store(true,std::memory_order_release);
            release_output();
            LOGE("audio: XAudio2 initialization failed: %08X",uint32_t(status));
            ready.set_exception(std::make_exception_ptr(OutputError(uint32_t(status))));
        };
        g_output_failed.store(false, std::memory_order_release);
        HRESULT status = FAILED(apartment) ? apartment : event_status;
        if(SUCCEEDED(status))status=XAudio2Create(&xa,0,XAUDIO2_DEFAULT_PROCESSOR);
        if (SUCCEEDED(status)) {
            status = xa->RegisterForCallbacks(&notifications);
            registered = SUCCEEDED(status);
        }
        if(SUCCEEDED(status))status=xa->CreateMasteringVoice(&master);
        if(SUCCEEDED(status))status=xa->CreateSourceVoice(&voice,&wf,0,XAUDIO2_DEFAULT_FREQ_RATIO,&notifications);
        if(FAILED(status)){fail(status);return;}
        // XBE_MUTE silences the output for automated runs on the owner's desktop. It turns the
        // mastering voice down and nothing else: the mixer still renders every voice, so the
        // guest's sound state and timing are exactly what they are in a normal run, and the
        // Windows mixer is never touched. Unset, the game is audible - that is the shipping
        // behaviour and this must never default on.
        if (const char* m = std::getenv("XBE_MUTE"); m && m[0] && std::strcmp(m, "0") != 0) {
            master->SetVolume(0.0f);
            LOGI("audio: XBE_MUTE, output silenced");
        }
        status=voice->Start();
        if (SUCCEEDED(status)) status = notifications.Error();
        if(FAILED(status)){fail(status);return;}
        {
            std::lock_guard lock(g_sample_voice_mutex);
            g_sample_voice = voice;
        }
        ready.set_value();
        try {
            uint32_t next_slot = 0;
            for (uint32_t submitted = 0; !stop.stop_requested() && SUCCEEDED(status = notifications.Error());) {
                // OnBufferEnd runs after the last byte is consumed. The FIFO
                // count is authoritative even if the event coalesces wakeups.
                if (submitted - notifications.Completed() >= kQueueDepth) {
                    if (WaitForSingleObject(wake, INFINITE) != WAIT_OBJECT_0) {
                        status = HRESULT_FROM_WIN32(GetLastError());
                        break;
                    }
                    continue;
                }
                // Paused for a capture: the voice stops with its queue kept and the mixer
                // renders nothing, so sound and every cursor resume where they stood.
                if (temp_recomp::FramePause::Held()) {
                    status = voice->Stop(0);
                    if (FAILED(status)) break;
                    temp_recomp::FramePause::WaitWhileHeld([&] { return stop.stop_requested(); });
                    if (stop.stop_requested()) break;
                    status = voice->Start(0);
                    if (FAILED(status)) break;
                    continue;
                }
                // A completion releases the oldest slot before this write.
                // Keep the slot cursor independent of the wrapping count.
                float* block = buffers.data() + next_slot * kFrames * channels;
                render(block, kFrames);
                if (stop.stop_requested()) break;
                XAUDIO2_BUFFER buffer{};
                buffer.AudioBytes = kFrames * channels * sizeof(float);
                buffer.pAudioData = reinterpret_cast<const BYTE*>(block);
                status = voice->SubmitSourceBuffer(&buffer);
                if (FAILED(status)) break;
                ++submitted;
                if (++next_slot == kQueueDepth) next_slot = 0;
            }
        } catch (const std::exception& error) {
            status = E_FAIL;
            LOGE("audio: output mixer failed: %s", error.what());
        }
        if (FAILED(status)) g_output_failed.store(true, std::memory_order_release);
        release_output();
        if (FAILED(status)) LOGE("audio: XAudio2 output stopped: %08X", uint32_t(status));
        else LOGR("audio: XAudio2 output released");
    };
    if (layout == SpeakerLayout::Surround51)
        g_output_worker = std::jthread(std::move(worker), std::integral_constant<SpeakerLayout, SpeakerLayout::Surround51>{});
    else
        g_output_worker = std::jthread(std::move(worker), std::integral_constant<SpeakerLayout, SpeakerLayout::Stereo>{});
    try {
        initialized.get();
    } catch (...) {
        g_output_worker.join();
        throw;
    }
}

void StopOutput() {
    std::lock_guard lock(g_output_mutex);
    if (g_output_worker.joinable()) {
        g_output_worker.request_stop();
        g_output_worker.join();
    }
    g_output_failed.store(false, std::memory_order_release);
}

}  // namespace audio
