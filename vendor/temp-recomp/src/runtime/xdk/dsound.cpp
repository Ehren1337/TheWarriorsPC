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
// Moved from the project's bundled XboxXBERecomp runtime/xdk/dsound.cpp.
// DirectSound (XDK 5849) on a host software mixer. Buffers and streams are read from guest memory as they play.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../audio/calculated3d.h"
#include "../audio/cursor_progress.h"
#include "../audio/output.h"
#include "../kernel/native_movie_wait.h"
#include "../audio_adpcm_block.h"
#include "../audio_buffer_storage.h"
#include "../audio_callback_scheduler.h"
#include "../audio_completion_queue.h"
#include "../audio_packet_queue.h"
#include "../audio_pcm16_mix.h"
#include "../audio_envelope.h"
#include "../audio_voice_filter.h"
#include "../audio_voice_mix.h"
#include "../audio_voice_routes.h"
#include "../core/log.h"
#include "../filesystem_services.h"
#include "../guest_backing_lease.h"
#include "../guest_memory.h"
#include "../kernel_object_services.h"
#include "../kernel_thread.h"
#include "../xbe_kernel_image.h"
#include "hle.h"
#include "layout.h"
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
#include "../core/guest_execution_scope.h"
#endif

using namespace kernel;

#ifndef XDK_DSound_RecordVersion
#define XDK_DSound_RecordVersion 0
#endif

#if XDK_DSound_RecordVersion == 3925 && HAS_TEMP_DSoundGpKeyTableInit && HAS_TEMP_DSoundGpDecodeProgram && \
    HAS_DSound_GpBootstrap && HAS_IDirectSound_DownloadEffectsImage && HAS_TEMP_DSoundListenerConstruct && \
    HAS_TEMP_DSoundSettingsConstruct && HAS_DSound_ListenerGpOwner && HAS_TEMP_DSoundListenerCommit && \
    HAS_TEMP_DSoundGpReadParameters && HAS_TEMP_DSoundGpWriteParameters && HAS_TEMP_DSoundGpCommitParameters
#include <optional>
#include "../audio/gp_processor.h"
#include "../audio_gp_effects_3925.h"
#define TEMP_RECOMP_AUDIO_GP 1
#if defined(TEMP_RECOMP_LEGACY_GP_DIAGNOSTIC)
#include <filesystem>
#include <windows.h>
#include "../audio/gp_provider.h"
#endif
#else
#define TEMP_RECOMP_AUDIO_GP 0
#endif

#if TEMP_RECOMP_AUDIO_GP && HAS_TEMP_DSoundSpatialAllocate && HAS_TEMP_DSoundSpatialCommit && \
    HAS_TEMP_DSoundSpatialCalculate && HAS_TEMP_DSoundSpatialPackGains && HAS_TEMP_DSoundSpatialDopplerPitch && \
    HAS_TEMP_DSoundSpatialSelectHrir && HAS_DSound_MixInputFormat
#include "../audio_spatial_mix_3925.h"
#define TEMP_RECOMP_AUDIO_GP_SPATIAL 1
#else
#define TEMP_RECOMP_AUDIO_GP_SPATIAL 0
#endif

#if HAS_DirectSoundGetSampleTime
HLE_STDCALL(DirectSoundGetSampleTime, 0) { return audio::SampleTime(); }
#endif

// configs written before the SDK knew the name
#ifndef SYM_IDirectSound_SynchPlayback
#define SYM_IDirectSound_SynchPlayback FFFFFF00
#define HAS_IDirectSound_SynchPlayback 0
#endif
#ifndef SYM_IDirectSound_DownloadEffectsImage
#define SYM_IDirectSound_DownloadEffectsImage FFFFFF01
#define HAS_IDirectSound_DownloadEffectsImage 0
#endif
#ifndef SYM_IDirectSound_GetEffectData
#define SYM_IDirectSound_GetEffectData FFFFFF02
#define HAS_IDirectSound_GetEffectData 0
#endif
#ifndef SYM_IDirectSound_CommitEffectData
#define SYM_IDirectSound_CommitEffectData FFFFFF03
#define HAS_IDirectSound_CommitEffectData 0
#endif
#ifndef SYM_IDirectSound_GetOutputLevels
#define SYM_IDirectSound_GetOutputLevels FFFFFF04
#define HAS_IDirectSound_GetOutputLevels 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetPlayRegion
#define SYM_IDirectSoundBuffer_SetPlayRegion FFFFFF05
#define HAS_IDirectSoundBuffer_SetPlayRegion 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetAllParameters
#define SYM_IDirectSoundBuffer_SetAllParameters FFFFFF06
#define HAS_IDirectSoundBuffer_SetAllParameters 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetFormat
#define SYM_IDirectSoundBuffer_SetFormat FFFFFF07
#define HAS_IDirectSoundBuffer_SetFormat 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetOutputBuffer
#define SYM_IDirectSoundBuffer_SetOutputBuffer FFFFFF08
#define HAS_IDirectSoundBuffer_SetOutputBuffer 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetRolloffCurve
#define SYM_IDirectSoundBuffer_SetRolloffCurve FFFFFF09
#define HAS_IDirectSoundBuffer_SetRolloffCurve 0
#endif
#ifndef SYM_IDirectSoundBuffer_StopEx
#define SYM_IDirectSoundBuffer_StopEx FFFFFF0A
#define HAS_IDirectSoundBuffer_StopEx 0
#endif
#ifndef SYM_DirectSoundUseLightHRTF
#define SYM_DirectSoundUseLightHRTF FFFFFF0B
#define HAS_DirectSoundUseLightHRTF 0
#endif
#ifndef SYM_IDirectSoundStream_SetEG
#define SYM_IDirectSoundStream_SetEG FFFFFF0C
#define HAS_IDirectSoundStream_SetEG 0
#endif

#ifndef SYM_IDirectSoundBuffer_PlayEx
#define SYM_IDirectSoundBuffer_PlayEx FFFFFF0D
#define HAS_IDirectSoundBuffer_PlayEx 0
#endif
#ifndef SYM_IDirectSoundBuffer_SetMode
#define SYM_IDirectSoundBuffer_SetMode FFFFFF0E
#define HAS_IDirectSoundBuffer_SetMode 0
#endif
#ifndef SYM_IDirectSound_CreateSoundStream
#define SYM_IDirectSound_CreateSoundStream FFFFFF0F
#define HAS_IDirectSound_CreateSoundStream 0
#endif
#ifndef SYM_CDirectSoundStream_SetOutputBuffer
#define SYM_CDirectSoundStream_SetOutputBuffer FFFFFF10
#define HAS_CDirectSoundStream_SetOutputBuffer 0
#endif
namespace {

constexpr uint32_t kStreamVtable = SYM(DSound_StreamVtable);  // CDirectSoundStream XMediaObject vtable
constexpr uint32_t kStreamVtable2 = SYM(DSound_StreamVtable2);
constexpr uint32_t kPacketPending = 0x8000000A, kFlushed = 0x80004004;  // E_PENDING, E_ABORT

// These owners outlive the voice map and its packets. The limits are supported
// logical native resources, enforced at admission rather than fabricated in GetCaps.
temp_recomp::AudioResourceBudget g_audio_resources({192, 64, 2047, UINT32_MAX});
temp_recomp::AudioPageRuns g_audio_page_runs(g_audio_resources);
temp_recomp::AudioResourceLease g_audio_device_resources;
std::vector<temp_recomp::AudioResourceLease> g_audio_effect_resources;

struct Packet {
    uint32_t data, size, completed_ptr, status_ptr, context;
    uint32_t used = 0;
};

#if TEMP_RECOMP_AUDIO_GP_SPATIAL
struct GpSpatial3925;
#endif

struct Voice {
    uint32_t obj = 0;
    uint32_t default_device = 0; // Older original silent-loop owner;not a borrowed buffer.
    bool stream = false;
    bool original_buffer = false; // CPU pool object and destructor remain with the original library.
    bool original_stream = false;
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    std::shared_ptr<GpSpatial3925> spatial;
#endif
    bool owned_system = false;
    int refs = 1;
    // format
    uint16_t tag = 1, channels = 1, bits = 16, align = 2;
    uint32_t rate = 48000;
    // buffer
    // play region in bytes from data, loop region in bytes from the play region
    uint32_t data = 0, bytes = 0, loop_start = 0, loop_len = 0, play_start = 0, play_len = 0;
    uint32_t owned = 0;  // memory the library made for the buffer
    bool playing = false, looping = false, paused = false;
    bool sync = false;  // held until IDirectSound_SynchPlayback
    bool held = false;  // stream: packets queue up until the title resumes it
    bool report_release = false;    // stream: flushed with ENVELOPE2, the end of the release shows in its status
    bool release_reported = false;  // it has ended; packets queue up until the next flush
    temp_recomp::AudioEnvelope envelope;
    temp_recomp::AudioVoiceFilter filter;
    float low_pass_history[2]{};  // the last samples behind the distance and occlusion filter
    bool active = false, ending = false;  // stream: took a packet since it went quiet, quiet again once they run out
    bool account_resources = false;
    double pos = 0;  // frames
    uint32_t freq = 0;  // Hz, or signed SDK pitch when pitch_mode is set
    uint32_t creation_flags = 0;
    // DSBCAPS_FXIN: the effects send bin (DSBUFFERDESC dwInputMixBin) it plays, 0xFF when not known
    uint8_t input_bin = 0xFF;
    // a routed voice sends through its owner's input bin: 31 for DSBCAPS_MIXIN
    uint8_t route_bin = 31;
    uint32_t output = 0, resume_frame = 0; // Older original buffer retains bytes,other voices retain frames.
    int32_t volume_mb = 0;
    uint32_t headroom_mb = 0;
    // stream
    uint32_t max_packets = 1, callback = 0, context = 0;
    temp_recomp::AudioPacketQueue<Packet> packets;
    // levels
    float volume = 1, headroom = 1;
    uint8_t nbins = 0, bin[8] = {};
    bool bins_explicit = false;
    int32_t bin_mb[32] = {};  // By mix bin;original older buffers retain packed slot order.
    std::vector<float> curve;  // rolloff
    std::shared_ptr<audio::CalculatedVoiceData> calculated;
    bool is3d = false;
    uint32_t mode = 0;  // DS3DMODE: 1 head relative, 2 disabled
    uint32_t pending_mode = 0;
    bool mode_pending = false;
    // CTRL3DDATA owns calculated parameters without a positional 3D object.
    bool use_shared_3d_data = false;
    bool pitch_mode = false;
    // The SDK's zero-initialized default amplitude envelope has release rate
    // zero. Retire its release on the audio thread after one 32-frame quantum.
    uint8_t release_remaining = 0;
    float p[3] = {}, min_dist = 1, max_dist = 1e9f;
    uint32_t owned_bytes = 0;
    temp_recomp::AudioAdpcmBlock adpcm;
    temp_recomp::AudioResourceLease resources;
    temp_recomp::AudioPageRef pages;  // the buffer's share of a mapped page run
};

using Done = temp_recomp::AudioCompletion;

std::recursive_mutex g_lock;
std::map<uint32_t, Voice> g_voices;
uint32_t g_route_edges = 0;
float g_listener[3] = {}, g_front[3] = {0, 0, 1}, g_top[3] = {0, 1, 0};
// Completed packets' callbacks, run as the XDK runs them: in DirectSoundDoWork on the title's thread, so they never
// overlap the title's own stream code. A stream flushed or released runs its own at once, before it is gone.
temp_recomp::AudioCompletionQueue g_done;
std::condition_variable_any g_done_cv;
thread_local std::vector<Done> t_flushed;  // run by the STREAM call that flushed them, once g_lock is let go
auto g_last_pump = std::chrono::steady_clock::time_point::min();
bool g_started = false;
bool g_output_started = false;
uint32_t g_ds = 0;

#include "audio_resources.inc"

float Db(int32_t hundredths) { return temp_recomp::AudioDecibelGain(hundredths); }

const Voice* OutputParent(const Voice& v) {
    if(!v.output)return nullptr;
    const auto parent=g_voices.find(v.output);
    if(parent==g_voices.end()||parent->second.stream)
        throw std::invalid_argument("Native audio output owner is missing");
    return &parent->second;
}
// DSBCAPS_MIXIN, or DSBCAPS_FXIN with a known send bin
bool IsMixInput(const Voice& v) {
    return !v.stream&&((v.creation_flags&0x2000u)||((v.creation_flags&0x80000u)&&v.input_bin<32));
}
bool SpatialProcessing(const Voice& v) {
    // Mix/FX inputs take precedence over the spatial flag in the SDK's
    // allocation class selector. They own data but do not execute its HRTF FIR.
    if(const Voice* parent=OutputParent(v);parent&&(parent->creation_flags&0x82000u))return false;
    return !(v.creation_flags&0x182000u)&&(v.is3d||(v.creation_flags&0x200010u));
}
bool CalculatedConfigured(const Voice& v) {
    // CTRL3DDATA ordinary voices consume these CPU gains directly. Keep the
    // existing positional mixer until its separate spatial DSP is implemented;
    // nonempty spatial-data submissions are rejected below before mutation.
    return v.calculated&&v.calculated->eligible&&!SpatialProcessing(v);
}
bool CalculatedActive(const Voice& v) {
    return CalculatedConfigured(v)&&v.use_shared_3d_data;
}
void RequireCalculatedPlayback(const Voice& v) {
    if(SpatialProcessing(v)&&v.calculated&&v.calculated->eligible&&v.calculated->updated)
        throw std::invalid_argument("Native spatial calculated-data playback is unsupported");
}
bool QuantizedVoice(const Voice& v) {
    return v.original_buffer||v.original_stream||CalculatedConfigured(v)||v.output||IsMixInput(v)||(v.bins_explicit&&!v.nbins);
}
// The voice's bins, or the SDK's own for its channels: front, then back; six channels use all speakers.
std::span<const uint8_t> BinsOf(const Voice& v) {
    static constexpr uint8_t four[]={0,1,4,5},six[]={0,1,2,3,4,5};
    if(v.nbins||v.bins_explicit)return {v.bin,v.nbins};
    if(v.channels>=6)return six;
    return v.channels>=4?std::span<const uint8_t>(four):std::span<const uint8_t>(six,2);
}
uint32_t BinCount(const Voice& v) {return uint32_t(BinsOf(v).size());}
int32_t BinVolume(const Voice& v,unsigned bin) {
    if(v.original_buffer||v.original_stream) {
        for(unsigned slot=0;slot<v.nbins;++slot)if(v.bin[slot]==bin)return v.bin_mb[slot];
        return 0;
    }
    return v.bin_mb[bin];
}
uint16_t BinAttenuation(const Voice& v,unsigned bin) {
    if(v.original_buffer||v.original_stream) {
        return temp_recomp::AudioLegacyAttenuation(v.headroom_mb, v.volume_mb, BinVolume(v, bin));
    }
    static const audio::CalculatedVoiceData empty;
    const auto& data=v.calculated?*v.calculated:empty;
    return data.Attenuation(bin,BinVolume(v,bin),CalculatedActive(v),v.volume_mb,v.headroom_mb);
}
float BinGain(const Voice& v,unsigned bin) {
    if(!QuantizedVoice(v))return Db(BinVolume(v,bin))*v.volume*v.headroom;
    return temp_recomp::AudioAttenuationGain(BinAttenuation(v, bin));
}
void InitializeCalculatedData(Voice& v,uint32_t flags) {
    v.creation_flags=flags;
    v.headroom_mb=(flags&0x382010u)?0:600;
    if(flags&0x400010u) {
        v.calculated=std::make_shared<audio::CalculatedVoiceData>();
        v.calculated->eligible=true;
        v.use_shared_3d_data=true;
    }
}

uint32_t FramesOf(const Voice& v, uint32_t bytes) {
    if (v.tag == 0x69) return bytes / (36u * v.channels) * 64;  // WAVE_FORMAT_XBOX_ADPCM
    return bytes / std::max<uint32_t>(v.align, 1);
}
uint32_t BytesOf(const Voice& v, uint32_t frames) {
    if (v.tag == 0x69) return frames / 64 * 36 * v.channels;
    return frames * v.align;
}

// Fetch both output channels using one format and ADPCM block lookup.
template<bool Adpcm>
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline)) inline
#elif defined(_MSC_VER)
__forceinline
#endif
temp_recomp::StereoSample SamplePair(Voice& v, uint32_t data, uint32_t frame) {
    if constexpr (Adpcm) {
        return v.adpcm.Read(data, frame, v.channels, [](uint32_t address) {
            return static_cast<const uint8_t*>(HostPtr(address));
        });
    }
    const uint32_t right_index = v.channels > 1 ? 1 : 0;
    const auto* bytes = static_cast<const uint8_t*>(HostPtr(data)) + frame * v.align;
    return temp_recomp::ReadPcmStereoFrame(bytes, v.bits, right_index);
}

void Complete(Voice& v, Packet& pk, uint32_t status) {
    // The guest can reuse the input storage as soon as completion is published.
    if (v.tag == 0x69) v.adpcm.InvalidateRange(pk.data, pk.size, v.channels);
    if (pk.completed_ptr) W32(pk.completed_ptr, status == 0 || v.original_stream ? pk.size : pk.used);
    if (pk.status_ptr) W32(pk.status_ptr, status);
    if (v.callback) {
        if (g_done.Push({v.obj, v.callback, v.context, pk.context, status}))
            g_done_cv.notify_one();
    } else if (pk.context) {
        if (ObjectRef e = FromHandle(pk.context)) SetEvent(*e);
    }
}

void Levels(Voice& v, float g[2][2]) {
    const auto bins = BinsOf(v);
    const auto count = uint32_t(bins.size());
    if ((v.channels == 1 || v.channels == 2) && count == 2 && bins[0] == 0 && bins[1] == 1) {
        float left, right;
        if (QuantizedVoice(v)) {
            const auto left_level = BinAttenuation(v, 0), right_level = BinAttenuation(v, 1);
            left = temp_recomp::AudioAttenuationGain(left_level);
            right = right_level == left_level ? left : temp_recomp::AudioAttenuationGain(right_level);
        } else {
            const auto left_level = BinVolume(v, 0), right_level = BinVolume(v, 1);
            left = Db(left_level) * v.volume * v.headroom;
            right = right_level == left_level ? left : Db(right_level) * v.volume * v.headroom;
        }
        left = std::max(0.0f, left);
        right = std::max(0.0f, right);
        g[0][0] = left;
        g[0][1] = v.channels == 1 ? right : 0.0f;
        g[1][0] = 0.0f;
        g[1][1] = v.channels == 2 ? right : 0.0f;
    } else {
        temp_recomp::AudioSpeakerLevels(v.channels, bins, v.output ? int(v.route_bin) : -1,
            [&](unsigned bin) { return BinGain(v, bin); }, g);
    }
    if (!v.is3d || v.mode == 2 || CalculatedActive(v)) return;
    temp_recomp::ApplyAudioSpatialLevels(v.mode == 1, v.p, g_listener, g_front, g_top,
                                       v.min_dist, v.max_dist, v.curve, g);
}

void RouteLevels(const Voice& v, float gains[2]) {
    gains[0] = gains[1] = 0;
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    if (v.spatial) {
        gains[0] = 1;  // the 3D filter takes the mono source as it is
        return;
    }
#endif
    if (!v.output) return;
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    if (v.original_buffer) {
        // The 3925 voice packs one destination slot using its overall gain.
        // That slot takes the first channel of the source hardware voice.
        gains[0] = temp_recomp::AudioAttenuationGain(
            temp_recomp::AudioLegacyAttenuation(v.headroom_mb, v.volume_mb, 0));
        return;
    }
#endif
    temp_recomp::AudioMixBusLevels(v.channels, {v.bin, v.nbins}, v.route_bin,
        [&](unsigned bin) { return BinGain(v, bin); }, gains);
}

// a stream goes quiet: the synch hold ends, a started one loses its pause as well
void Deactivate(Voice& v) {
    v.sync = false;
    v.envelope.Stop();
    v.low_pass_history[0] = v.low_pass_history[1] = 0;
    v.filter.Reset();
    if (v.active) v.active = v.paused = v.ending = false;
    if(v.stream)ReleaseAudioHardware(v);
}

int32_t RawPitch(const Voice& v) {
    if(v.pitch_mode)return int32_t(v.freq);
    return temp_recomp::AudioFrequencyPitch(v.freq ? v.freq : v.rate);
}
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
int32_t SpatialDoppler(const Voice& v);
bool MixGpSpatial(Voice& v, temp_recomp::AudioGpMixBlock& out, uint32_t frames, const float* input);
#endif
double PlaybackStep(const Voice& v) {
    // The SDK's mix/FX input class always runs at the 48kHz bus rate.
    if(v.creation_flags&0x182000u)return 1.0;
    // The SDK's CPU calculator clamps the signed 4.12 octave pitch before
    // publishing it. Zero pitch is 48kHz, independent of the source format.
    if(CalculatedConfigured(v)||v.output) {
        uint32_t pitch=uint32_t(RawPitch(v));
        if(CalculatedActive(v))pitch+=v.calculated->words[9];
        if(const Voice* parent=OutputParent(v)) {
            pitch+=uint32_t(RawPitch(*parent));
            if(parent->calculated&&parent->calculated->eligible)pitch+=parent->calculated->words[9];
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
            pitch += uint32_t(SpatialDoppler(*parent));
#endif
        }
        return temp_recomp::AudioPitchStep(audio::CalculatedVoiceData::Signed(pitch));
    }
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    if(v.spatial)return temp_recomp::AudioPitchStep(RawPitch(v)+SpatialDoppler(v));
#endif
    if(v.pitch_mode)return temp_recomp::AudioPitchStep(int32_t(v.freq));
    return double(v.freq?v.freq:v.rate)/audio::kRate;
}

void OnEmptyStream(Voice& v) {
    v.pos = 0;
    if (v.ending) Deactivate(v);
    ReleaseDeferredAudioHardware(v);
}

// The feedback of the one-pole low pass (I3DL2) that a 3D voice runs in every filter mode. The library puts the
// direct path's coefficient in word 12 and the reverb's in word 13; only the direct path is heard here.
float CalculatedLowPass(const Voice& v) {
    if (!(v.creation_flags & 0x200010u) || !v.use_shared_3d_data || !CalculatedActive(v)) return 0;
    return float(v.calculated->words[12] & 0xffffu) / 65536;
}

void OnEnvelopeReleased(Voice& v) {
    if (v.stream) {
        v.packets.ForEach([&](Packet& packet) { Complete(v, packet, kFlushed); });
        v.packets.clear();
        v.pos = 0;
        v.release_reported = std::exchange(v.report_release, false);
        Deactivate(v);
        return;
    }
    v.playing = false;
    v.resume_frame = uint32_t(v.pos);
    ReleaseDeferredAudioHardware(v);
}

// DSENVELOPEDESC: envelope, mode, delay, attack, hold, decay, release, sustain, pitch scale, filter cutoff
void SetEnvelope(Voice& v, uint32_t description) {
    std::array<uint32_t, 10> d;
    for (unsigned i = 0; i < d.size(); ++i) d[i] = R32(description + i * 4);
    const auto unsupported = [&](const char* what) {
        LOGE("dsound: envelope %u mode %u, pitch %d, filter %d: %s", d[0], d[1], int32_t(d[8]), int32_t(d[9]), what);
        throw std::invalid_argument(what);
    };
    if (d[0] > 1 || d[1] > 3) unsupported("Unknown voice envelope");
    if (d[0] == 0) {  // it drives the pitch and the filter only
        if (d[1] && (d[8] || d[9])) unsupported("Native pitch and filter envelopes are unsupported");
        return;
    }
#if TEMP_RECOMP_AUDIO_GP
    if (d[1]) unsupported("Native voice envelopes before the effects processor are unsupported");
#endif
    using Phase = temp_recomp::AudioEnvelope::Phase;
    constexpr Phase first[]{Phase::Off, Phase::Delay, Phase::Attack, Phase::Hold};
    v.envelope.Configure({first[d[1]], d[2] & 0xfffu, d[3] & 0xfffu, d[4] & 0xfffu, d[5] & 0xfffu, d[6] & 0xfffu, d[7]});
}
// DSLFODESC: oscillator, delay, delta, pitch, filter cutoff and amplitude modulation
void SetOscillator(uint32_t description) {
    const auto pitch = R32(description + 12), cutoff = R32(description + 16), amplitude = R32(description + 20);
    if (!pitch && !cutoff && !amplitude) return;
    LOGE("dsound: oscillator %u, delay %u, delta %u: pitch %d, filter %d, amplitude %d", R32(description),
         R32(description + 4), R32(description + 8), int32_t(pitch), int32_t(cutoff), int32_t(amplitude));
    throw std::invalid_argument("Native voice oscillators are unsupported");
}
// DSFILTERDESC: mode, Q, then two words for each channel: the DLS2 cutoff and resonance (mode 1) or the
// parametric equalizer's frequency and gain (mode 2). The library puts the first pair in the voice's FCA and the
// second in FCB, which a 3D voice gives to its I3DL2 filter instead.
void SetVoiceFilter(Voice& v, uint32_t description) {
    const uint32_t mode = R32(description), q = R32(description + 4);
    if (mode > 2) {
        LOGE("dsound: filter mode %u, Q %u: %04X %04X %04X %04X", mode, q, R32(description + 8),
             R32(description + 12), R32(description + 16), R32(description + 20));
        throw std::invalid_argument("Native multi-mode voice filters are unsupported");
    }
    if (!mode) return v.filter.Bypass();
    for (unsigned channel = 0; channel < 2; ++channel) {  // a mono voice's one filter covers both sides
        const uint32_t own = description + 8 + (v.channels > 1 ? channel * 8 : 0);
        const auto first = uint16_t(R32(own)), second = uint16_t(R32(own + 4));
        if (mode == 1) v.filter.Configure(channel, first, second);
        else v.filter.ConfigureEqualizer(channel, first, second, q);
    }
#if TEMP_RECOMP_AUDIO_GP
    if (v.filter.Audible()) throw std::invalid_argument("Native voice filters before the effects processor are unsupported");
#endif
}

struct DirectSoundMixAccess {
    static constexpr auto ComputeLevels = &Levels;
    static constexpr auto ComputeSendLevels = &RouteLevels;
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    static constexpr auto MixSpatial = &MixGpSpatial;
#endif
    static temp_recomp::AudioGpVoiceSends ComputeGpSends(const Voice& voice) {
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
        if (voice.spatial || (voice.original_buffer && voice.output)) return {};
#endif
        return temp_recomp::AudioGpVoiceSends::Capture(voice.channels, BinsOf(voice),
            voice.output != 0, [&](unsigned bin) { return BinGain(voice, bin); });
    }
    static constexpr auto Step = &PlaybackStep;
    static constexpr auto Frames = &FramesOf;
    static constexpr auto Bytes = &BytesOf;
    static const uint8_t* ReadSource(uint32_t address) { return static_cast<const uint8_t*>(HostPtr(address)); }
    template<bool Adpcm>
    static constexpr auto ReadSample = &SamplePair<Adpcm>;
    static constexpr auto CompletePacket = &Complete;
    static constexpr auto StreamEmpty = &OnEmptyStream;
    static constexpr auto ReleasePendingVoice = &ReleaseDeferredAudioHardware;
    static constexpr auto UsesMixBus = &IsMixInput;
    static constexpr auto HasCalculatedPitch = &CalculatedConfigured;
    static constexpr auto EnvelopeReleased = &OnEnvelopeReleased;
    static constexpr auto LowPass = &CalculatedLowPass;
};

#if TEMP_RECOMP_AUDIO_GP
#include "audio_gp_3925.inc"
#endif
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
#include "audio_spatial_3925.inc"
#else
void PublishGpSpatialVolume(X86Context&, Voice&) {}
#endif

void PublishDirectSoundCursorProgress() noexcept {
#ifdef _WIN32
    audio::direct_sound_cursor_progress.Publish();
#endif
}

void Render(float* out, uint32_t frames) {
    if(!frames)return;
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
    const auto executing = guest_execution::Enter();
#endif
    std::lock_guard<std::recursive_mutex> lock(g_lock);
#if TEMP_RECOMP_AUDIO_GP
    if (g_gp_session) g_gp_session->Render(out, frames);
    else {
        // Before an effects image is installed, retain the ordinary stereo
        // mixer on the front pair of the already-open six-channel voice.
        std::array<float, audio::kOutputBlockFrames * 2> stereo{};
        if (frames > audio::kOutputBlockFrames) throw std::invalid_argument("Oversized native audio block");
        temp_recomp::MixAudioVoices<DirectSoundMixAccess>(g_voices, stereo.data(), frames, g_route_edges != 0);
        constexpr auto channels = temp_recomp::kAudioGpSpeakerCount;
        for (uint32_t frame = 0; frame < frames; ++frame) {
            auto* destination = out + frame * channels;
            destination[0] = stereo[frame * 2];
            destination[1] = stereo[frame * 2 + 1];
            std::fill_n(destination + 2, channels - 2, 0.0f);
        }
    }
#else
    std::memset(out, 0, frames * 2 * sizeof(float));
    temp_recomp::MixAudioVoices<DirectSoundMixAccess>(g_voices, out, frames, g_route_edges != 0);
#endif
    PublishDirectSoundCursorProgress();
}

void Run(X86Context& ctx, const std::vector<Done>& done) {
    for (const Done& d : done) CallGuest(ctx, d.callback, {d.context, d.packet_context, d.status});
}

void Start() {
    if (g_started) return;
    if (!g_output_started) {
        constexpr auto layout = TEMP_RECOMP_AUDIO_GP
            ? audio::SpeakerLayout::Surround51 : audio::SpeakerLayout::Stereo;
        audio::StartOutput(Render, layout);
        g_output_started = true;
    }
    // for a title that never calls DirectSoundDoWork: its callbacks come from here instead
    StartHostThread("dsound", [](X86Context& ctx) {
        for (;;) {
            std::vector<Done> done;
            {
                std::unique_lock<std::recursive_mutex> lock(g_lock);
                temp_recomp::WaitForAudioCallbacks(g_done_cv, lock, g_last_pump, [] { return !g_done.empty(); });
                done = g_done.Take();
            }
            Run(ctx, done);
        }
    });
    g_started=true;
}

// WAVEFORMATEX
void ReadFormat(Voice& v, uint32_t wfx) {
    if (!wfx) return;
    v.tag = R16(wfx);
    v.channels = std::max<uint16_t>(R16(wfx + 2), 1);
    v.rate = R32(wfx + 4);
    v.align = std::max<uint16_t>(R16(wfx + 12), 1);
    v.bits = R16(wfx + 14);
    if (v.tag != 1 && v.tag != 0x69) LOG_FIRST(8, "dsound: format tag %X not supported", v.tag);
}

// DSMIXBINS: the voice's bins and their volumes
void EnsureRouteBins(Voice& v) {
    if(!v.output)return;
    unsigned present=0;
    for(unsigned i=0;i<v.nbins;++i)present+=v.bin[i]==v.route_bin;
    if(present>=v.channels)return;
    const unsigned add=v.channels-present;
    if(v.nbins+add>8)v.nbins=uint8_t(8-add);
    for(unsigned i=0;i<add;++i)v.bin[v.nbins++]=v.route_bin;
    v.bins_explicit=true;
}
void SetBins(Voice& v, uint32_t mixbins) {
    v.nbins = 0;  // none listed: front left and right
    v.bins_explicit=mixbins!=0;
    if (!mixbins) {
        if(v.creation_flags&0x200010u) {
            constexpr uint8_t defaults[]={6,8,7,9,10};
            std::copy(std::begin(defaults),std::end(defaults),v.bin);
            v.nbins=5;v.bins_explicit=true;
            for(const auto bin:defaults)v.bin_mb[bin]=0;
        } else if(v.output) {
            v.bins_explicit=true;
        }
        EnsureRouteBins(v);return;
    }
    uint32_t n = std::min<uint32_t>(R32(mixbins), 8), pairs = R32(mixbins + 4);
    for (uint32_t i = 0; i < n; i++) {
        v.bin[i] = R32(pairs + i * 8) & 31;
        v.bin_mb[v.bin[i]] = int32_t(R32(pairs + i * 8 + 4));
    }
    v.nbins = uint8_t(n);
    EnsureRouteBins(v);
}
// volumes only, the bins stay
void SetBinVolumes(Voice& v, uint32_t mixbins) {
    if (!mixbins) return;
    uint32_t n = std::min<uint32_t>(R32(mixbins), 32), pairs = R32(mixbins + 4);
    for (uint32_t i = 0; i < n; i++) v.bin_mb[R32(pairs + i * 8) & 31] = int32_t(R32(pairs + i * 8 + 4));
}
// 600 mB unless 3D or a mix in or effect in buffer
float DefaultHeadroom(uint32_t flags) { return flags & 0x382010 ? 1.0f : Db(-600); }

Voice* Find(uint32_t obj) {
    auto it = g_voices.find(obj);
    return it == g_voices.end() ? nullptr : &it->second;
}

// Reviewed SDK class adapters, resolved only through actual native ownership.
// The caller holds g_lock. Unowned CPU-only XACT records stay with original code.
Voice* FindNativeVoice(uint32_t internal) {
    Voice* buffer=internal<=UINT32_MAX-0x1c?Find(internal+0x1c):nullptr;
    Voice* stream=internal>=4?Find(internal-4):nullptr;
    if(buffer&&buffer->stream)buffer=nullptr;
    if(stream&&!stream->stream)stream=nullptr;
    if(buffer&&stream)throw std::invalid_argument("Ambiguous native audio voice owner");
    return buffer?buffer:stream;
}

uint32_t NewBuffer(uint32_t desc, uint32_t out) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    try { Start(); }
    catch (const audio::OutputError& error) { return error.status; }
    uint32_t obj = mem::AllocSystem(0x40);
    if(!obj)return 0x8007000Eu;
    std::memset(HostPtr(obj), 0, 0x40);
    Voice v;
    v.obj = obj;
    v.account_resources=true;
    uint32_t owned=0;bool inserted=false;
    try {
    uint32_t flags = R32(desc + 4), bytes = R32(desc + 8);  // DSBUFFERDESC: size, flags, bytes, format, mix bins
    v.creation_flags=flags;
#if !TEMP_RECOMP_AUDIO_GP
    // The library gives an FX input the mix-input format and, as its data, the effects processor's copy of
    // the send bin in dwInputMixBin. Without the processor only the voices routed to it reach that copy.
    if(flags&0x80000u)v.input_bin=uint8_t(R32(desc+0x14)&31);
#endif
    if(IsMixInput(v)) {
        v.tag=1;v.channels=1;v.rate=48000;v.align=4;v.bits=24;
    } else ReadFormat(v, R32(desc + 12));
    SetBins(v, R32(desc + 16));
    v.is3d = flags & 0x10;  // DSBCAPS_CTRL3D
    v.headroom = DefaultHeadroom(flags);
    InitializeCalculatedData(v,flags);
    v.bytes=v.play_len=v.loop_len=bytes;v.owned_bytes=bytes;
    if(!UpdateAudioResources(v,(flags&0x40000u)==0)){mem::FreeSystem(obj);return 0x88780032u;}
    if (bytes) {
        owned=v.data=v.owned=mem::AllocContiguous(bytes, 0, 0xFFFFFFFF, 4);
        if(!owned){mem::FreeSystem(obj);return 0x8007000Eu;}
        if(!UpdateAudioResources(v,(flags&0x40000u)==0)){mem::FreeContiguous(owned);mem::FreeSystem(obj);return 0x88780032u;}
    }
    inserted=g_voices.emplace(obj,std::move(v)).second;
    if(!inserted)throw std::logic_error("Native sound allocator reused a live voice");
    W32(out, obj);
    return 0;
    }catch(...){if(inserted)g_voices.erase(obj);if(owned)mem::FreeContiguous(owned);mem::FreeSystem(obj);throw;}
}

float F32(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

void ApplyCalculatedData(Voice& v,uint32_t source) {
    const uint32_t dirty=R32(source);
    if(!(dirty&0xffu))return;
    // The SDK separates CTRL3DDATA (an owned calculation record) from voices
    // allocated to its spatial processing class. Do not silently feed a
    // spatial voice into the existing stereo fold while its DSP is unfinished.
    if(SpatialProcessing(v)) {
        LOGE("dsound: unsupported spatial calculated update: dirty %08X, creation %08X, voice %08X",dirty,v.creation_flags,v.obj);
        throw std::invalid_argument("Native spatial voice calculated-data processing is unsupported");
    }
    const bool eligible=(v.creation_flags&0x400010u)!=0;
    if(!eligible&&!(dirty&0x40u))return;
    std::array<uint32_t,14> snapshot{};snapshot[0]=dirty;
    constexpr unsigned begin[]={1,2,3,5,7,9,10,12};
    constexpr unsigned count[]={1,1,2,2,2,1,2,2};
    for(unsigned group=0;group<8;++group)if((dirty&(1u<<group))&&(eligible||group==6))
        for(unsigned i=0;i<count[group];++i)snapshot[begin[group]+i]=R32(source+(begin[group]+i)*4);
    auto pending=v.calculated?std::make_shared<audio::CalculatedVoiceData>(*v.calculated):
        std::make_shared<audio::CalculatedVoiceData>();
    pending->eligible=eligible;
    pending->Apply(snapshot);
    // This publishes a complete synchronous copy. Only this owned record is
    // consumed later; a caller may immediately clear/free/reuse its source.
    v.calculated=std::move(pending);
}

uint32_t VoiceProperties(Voice& v,uint32_t out) {
    // The reviewed DSVOICEPROPS record contains eight bin/attenuation pairs,
    // effective pitch, then five externally calculated 3D contributions. Query
    // only the non-spatial layouts whose native gain/pitch consumers are present.
    const bool calculated=CalculatedConfigured(v),quantized=QuantizedVoice(v);
    const auto bins=BinsOf(v);
    const bool many=v.channels==4||v.channels==6;
    if(SpatialProcessing(v)||!std::isfinite(v.volume)||!std::isfinite(v.headroom)||(v.channels!=1&&v.channels!=2&&!many)||
       (!quantized&&!many&&v.nbins&&(v.nbins!=2||v.bin[0]!=0||v.bin[1]!=1))) {
        LOGE("dsound: voice properties of %08X: creation %08X, stream %d, %u channels, %u bins from %u, 3D %d, output %08X", v.obj,
             v.creation_flags, v.stream, v.channels, v.nbins, v.nbins ? v.bin[0] : 0u, v.is3d, v.output);
        throw std::invalid_argument("Native voice-properties query requires a supported non-spatial layout");
    }
    float gains[2][2];Levels(v,gains);
    const auto attenuation=[](float gain) -> uint32_t {
        if(!std::isfinite(gain)||gain<0||gain>1)
            throw std::invalid_argument("Native voice-properties gain is outside the SDK attenuation range");
        return uint32_t(gain==0?-10000:std::clamp(int(std::lround(2000.0*std::log10(double(gain)))),-10000,0));
    };
    const double step=PlaybackStep(v);
    if(!std::isfinite(step)||step<=0)throw std::invalid_argument("Invalid native voice-properties playback rate");
    const int pitch=int(std::lround(4096.0*std::log2(step)));
    if(pitch< -32767||pitch>8191)throw std::invalid_argument("Native voice-properties pitch is outside the SDK range");
    std::array<uint32_t,23> result{};
    result[0]=uint32_t(bins.size());
    for(unsigned i=0;i<8;++i){result[1+i*2]=UINT32_MAX;result[2+i*2]=uint32_t(-10000);}
    if(quantized) {
        std::array<uint16_t,8> units{};
        for(unsigned i=0;i<result[0];++i) {
            const unsigned bin=bins[i];
            units[i]=BinAttenuation(v,bin);
        }
        // The reviewed SDK query decodes slot 7's middle nibble from slot 6.
        // Preserve this observable query quirk; playback uses each actual gain.
        if(result[0]==8)units[7]=uint16_t((units[7]&~0xf0u)|(units[6]&0xf0u));
        for(unsigned i=0;i<result[0];++i) {
            const unsigned bin=bins[i];
            result[1+i*2]=bin;
            result[2+i*2]=uint32_t(-int32_t((uint32_t(units[i])*100)>>6));
        }
        if(calculated&&v.use_shared_3d_data)
            for(unsigned i=0;i<5;++i)result[18+i]=v.calculated->words[std::array<unsigned,5>{1,2,9,7,8}[i]];
    } else if(many) {
        for(unsigned i=0;i<bins.size();++i){result[1+i*2]=bins[i];result[2+i*2]=attenuation(BinGain(v,bins[i]));}
    } else {
        result[1]=0;result[2]=attenuation(gains[0][0]);
        result[3]=1;result[4]=attenuation(gains[v.channels==1?0:1][1]);
    }
    result[17]=uint32_t(pitch);
    // Compose/validate all fields before publishing anything to the caller.
    for(unsigned i=0;i<result.size();++i)W32(out+i*4,result[i]);
    return 0;
}

}  // namespace

// device

#if HAS_TEMP_DSoundVoiceDataUse
HLE_ABI_(hle_abi_TEMP_DSoundVoiceDataUse, hle_args_TEMP_DSoundVoiceDataUse,
    "TEMP_DSoundVoiceDataUse", ::hle::Map{},
    !hle_abi_TEMP_DSoundVoiceDataUse::map.mapped||hle_abi_TEMP_DSoundVoiceDataUse::map.n==2)
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundVoiceDataUse));
X86_FUNC(GUEST(TEMP_DSoundVoiceDataUse)) {
    hle_args_TEMP_DSoundVoiceDataUse a{ctx};
    bool native=false;
    {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if(Voice* voice=FindNativeVoice(a[0])){voice->use_shared_3d_data=(a[1]!=0);native=true;}
    }
    if(native||!a[0]||a[0]>UINT32_MAX-0x1c){
        kernel::Return(ctx,native?0:0x80004005u,
            hle_abi_TEMP_DSoundVoiceDataUse::map.mapped?hle_abi_TEMP_DSoundVoiceDataUse::map.pops:2);
        return;
    }
    // XACT also owns original CPU-only shared-data records. This reviewed leaf
    // only updates their RAM flag; retain the complete original CPU effects.
    // No native mutex is held while entering the original implementation.
    GUEST_ORIG(TEMP_DSoundVoiceDataUse)(ctx,base);
}
#endif

#if HAS_TEMP_DSoundVoiceDataApply
HLE_ABI_(hle_abi_TEMP_DSoundVoiceDataApply, hle_args_TEMP_DSoundVoiceDataApply,
    "TEMP_DSoundVoiceDataApply", ::hle::Map{},
    !hle_abi_TEMP_DSoundVoiceDataApply::map.mapped||hle_abi_TEMP_DSoundVoiceDataApply::map.n==2)
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundVoiceDataApply));
X86_FUNC(GUEST(TEMP_DSoundVoiceDataApply)) {
    hle_args_TEMP_DSoundVoiceDataApply a{ctx};
    bool native=false;
    {
        std::lock_guard<std::recursive_mutex> lock(g_lock);
        if(Voice* voice=FindNativeVoice(a[0])) {
            ApplyCalculatedData(*voice,a[1]);
            native=true;
        }
    }
    if(native||!a[0]||a[0]>UINT32_MAX-0x1c) {
        kernel::Return(ctx,native?0:0x80004005u,
            hle_abi_TEMP_DSoundVoiceDataApply::map.mapped?hle_abi_TEMP_DSoundVoiceDataApply::map.pops:2);
        return;
    }
    GUEST_ORIG(TEMP_DSoundVoiceDataApply)(ctx,base);
}
#endif

#if HAS_TEMP_DSoundVoicePitch
HLE_ABI_(hle_abi_TEMP_DSoundVoicePitch, hle_args_TEMP_DSoundVoicePitch,
    "TEMP_DSoundVoicePitch", ::hle::Map{},
    !hle_abi_TEMP_DSoundVoicePitch::map.mapped||hle_abi_TEMP_DSoundVoicePitch::map.n==2)
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundVoicePitch));
X86_FUNC(GUEST(TEMP_DSoundVoicePitch)) {
    hle_args_TEMP_DSoundVoicePitch a{ctx};
    bool native=false;
    {
        std::lock_guard<std::recursive_mutex> lock(g_lock);
        if(Voice* voice=FindNativeVoice(a[0])) {
            voice->freq=a[1];voice->pitch_mode=true;native=true;
        }
    }
    if(native||!a[0]||a[0]>UINT32_MAX-0x1c) {
        kernel::Return(ctx,native?0:0x80004005u,
            hle_abi_TEMP_DSoundVoicePitch::map.mapped?hle_abi_TEMP_DSoundVoicePitch::map.pops:2);
        return;
    }
    GUEST_ORIG(TEMP_DSoundVoicePitch)(ctx,base);
}
#endif

#if HAS_TEMP_DSoundVoiceProperties
HLE_ABI_(hle_abi_TEMP_DSoundVoiceProperties, hle_args_TEMP_DSoundVoiceProperties,
    "TEMP_DSoundVoiceProperties", ::hle::Map{},
    !hle_abi_TEMP_DSoundVoiceProperties::map.mapped||hle_abi_TEMP_DSoundVoiceProperties::map.n==2)
X86_EXTERN_FUNC(GUEST_ORIG(TEMP_DSoundVoiceProperties));
X86_FUNC(GUEST(TEMP_DSoundVoiceProperties)) {
    hle_args_TEMP_DSoundVoiceProperties a{ctx};
    bool native=false;
    {
        std::lock_guard<std::recursive_mutex> lock(g_lock);
        if(Voice* voice=FindNativeVoice(a[0])) {VoiceProperties(*voice,a[1]);native=true;}
    }
    if(native||!a[0]||a[0]>UINT32_MAX-0x1c) {
        kernel::Return(ctx,native?0:0x80004005u,
            hle_abi_TEMP_DSoundVoiceProperties::map.mapped?hle_abi_TEMP_DSoundVoiceProperties::map.pops:2);
        return;
    }
    GUEST_ORIG(TEMP_DSoundVoiceProperties)(ctx,base);
}
#endif

// DSOUND objects are the host's; .XTLID names linked exports that would still run console code on them
static void AuditExports() {
    static const uint32_t handled[] = {
        SYM(DirectSoundCreate), SYM(IDirectSound_Release), SYM(DirectSoundUseFullHRTF), SYM(DirectSoundUseLightHRTF),
        SYM(IDirectSound_GetSpeakerConfig),
#if HAS_IDirectSound_GetCaps
        SYM(IDirectSound_GetCaps),
#endif
        SYM(IDirectSound_SetEffectData), SYM(IDirectSound_EnableHeadphones), SYM(IDirectSound_SetMixBinHeadroom),
        SYM(IDirectSound_CommitDeferredSettings), SYM(IDirectSound_SetDopplerFactor), SYM(IDirectSound_SetRolloffFactor),
        SYM(IDirectSound_SetDistanceFactor), SYM(IDirectSound_SetVelocity), SYM(IDirectSound_SetI3DL2Listener),
        SYM(IDirectSound_SetPosition), SYM(IDirectSound_SetOrientation), SYM(IDirectSound_SynchPlayback), SYM(DirectSoundDoWork),
        SYM(IDirectSound_DownloadEffectsImage), SYM(IDirectSound_GetEffectData), SYM(IDirectSound_CommitEffectData),
        SYM(IDirectSound_GetOutputLevels), SYM(IDirectSoundBuffer_SetPlayRegion), SYM(IDirectSoundBuffer_SetAllParameters),
        SYM(IDirectSoundBuffer_SetMode),
        SYM(IDirectSoundBuffer_SetFormat), SYM(IDirectSoundBuffer_SetOutputBuffer), SYM(IDirectSoundBuffer_SetRolloffCurve),
        SYM(IDirectSoundBuffer_StopEx),
        SYM(XAudioDownloadEffectsImage), SYM(DirectSoundCreateBuffer), SYM(IDirectSound_CreateSoundBuffer),
        SYM(IDirectSoundBuffer_Release), SYM(IDirectSoundBuffer_Unlock), SYM(IDirectSoundBuffer_SetBufferData),
        SYM(IDirectSoundBuffer_Play), SYM(IDirectSoundBuffer_PlayEx), SYM(IDirectSoundBuffer_Stop), SYM(IDirectSoundBuffer_Pause), SYM(IDirectSoundBuffer_SetLoopRegion),
        SYM(IDirectSoundBuffer_GetStatus), SYM(IDirectSoundBuffer_GetCurrentPosition), SYM(IDirectSoundBuffer_SetCurrentPosition),
        SYM(IDirectSoundBuffer_Lock), SYM(IDirectSoundBuffer_SetVolume), SYM(IDirectSoundBuffer_SetFrequency),
        SYM(IDirectSoundBuffer_SetFilter), SYM(IDirectSoundBuffer_SetHeadroom), SYM(IDirectSoundBuffer_SetMixBinVolumes),
        SYM(IDirectSoundBuffer_SetMixBins), SYM(IDirectSoundBuffer_SetMaxDistance), SYM(IDirectSoundBuffer_SetMinDistance),
        SYM(IDirectSoundBuffer_SetPosition), SYM(IDirectSoundBuffer_SetVelocity), SYM(IDirectSoundBuffer_SetI3DL2Source),
        SYM(DirectSoundCreateStream), SYM(IDirectSound_CreateSoundStream), SYM(CDirectSoundStream_AddRef), SYM(CDirectSoundStream_SetFormat),
        SYM(CDirectSoundStream_Release), SYM(CDirectSoundStream_GetInfo), SYM(CDirectSoundStream_GetStatus),
        SYM(CDirectSoundStream_Process), SYM(CDirectSoundStream_Discontinuity), SYM(CDirectSoundStream_Flush),
        SYM(CDirectSoundStream_FlushEx), SYM(CDirectSoundStream_Pause), SYM(CDirectSoundStream_SetVolume),
        SYM(CDirectSoundStream_SetFrequency), SYM(CDirectSoundStream_SetFilter), SYM(CDirectSoundStream_SetHeadroom),
        SYM(CDirectSoundStream_SetMixBinVolumes), SYM(CDirectSoundStream_SetMixBins), SYM(CDirectSoundStream_SetOutputBuffer), SYM(CDirectSoundStream_SetMaxDistance),
        SYM(CDirectSoundStream_SetMinDistance), SYM(CDirectSoundStream_SetPosition), SYM(CDirectSoundStream_SetVelocity),
        SYM(CDirectSoundStream_SetI3DL2Source), SYM(IDirectSoundStream_SetEG),
#if HAS_IDirectSoundStream_SetLFO
        SYM(IDirectSoundStream_SetLFO),
#endif
#if HAS_IDirectSoundBuffer_SetEG
        SYM(IDirectSoundBuffer_SetEG),
#endif
#if HAS_IDirectSoundBuffer_SetLFO
        SYM(IDirectSoundBuffer_SetLFO),
#endif
#if HAS_IDirectSoundBuffer_SetPitch
        SYM(IDirectSoundBuffer_SetPitch),
#endif
#if HAS_CDirectSoundStream_SetPitch
        SYM(CDirectSoundStream_SetPitch),
#endif
#if HAS_CDirectSoundStream_SetMode
        SYM(CDirectSoundStream_SetMode),
#endif
#if HAS_CDirectSoundStream_SetAllParameters
        SYM(CDirectSoundStream_SetAllParameters),
#endif
#if HAS_CDirectSoundStream_SetRolloffCurve
        SYM(CDirectSoundStream_SetRolloffCurve),
#endif
    };
    std::string left;
    // the library's own section: the WMA decoder shares the export ids and touches no DSOUND object
    uint32_t lo = 0, hi = 0;
    for (auto& s : g_image->sections)
        if (SYM(DirectSoundCreate) - s.va < s.vsize) lo = s.va, hi = s.va + s.vsize;
    for (auto& s : g_image->sections)
        for (uint32_t o = 0; s.name == ".XTLID" && o + 8 <= std::min(s.vsize, s.rsize); o += 8) {
            uint32_t id = g_image->U32(s.raw + o), va = g_image->U32(s.raw + o + 4);
            auto done = [&](uint32_t f) { return std::find(std::begin(handled), std::end(handled), f) != std::end(handled); };
            // a jmp to a host version is covered by it
            if (id >> 16 != 0xB || va < lo || va >= hi || !dispatch::Find(va) || done(va) ||  // 0xB: DSOUND's library id
                (G<uint8_t>(va) == 0xE9 && done(va + 5 + R32(va + 1))))
                continue;
            char b[24];
            std::snprintf(b, sizeof b, " %05X at %08X", id, va);
            left += b;
        }
    if (!left.empty()) LOGW("dsound: exports running their original code:%s", left.c_str());
}

#if XDK_DSound_RecordVersion != 3925
HLE_STDCALL(DirectSoundCreate, 3) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    try { Start(); }
    catch (const audio::OutputError& error) { return error.status; }
    if (!g_ds) {
        AuditExports();
        if(!g_audio_device_resources.try_replace(g_audio_resources,{0,0,0,AudioSystemBytes(0x40)}))return 0x8007000Eu;
        g_ds = mem::AllocSystem(0x40);
        if(!g_ds){g_audio_device_resources.reset();return 0x8007000Eu;}
        std::memset(HostPtr(g_ds), 0, 0x40);
    }
    W32(a[1], g_ds);
    return 0;
}
HLE_STDCALL(IDirectSound_Release, 1) { return 0; }
#if HAS_IDirectSound_AddRef
HLE_STDCALL(IDirectSound_AddRef, 1) { return 1; }  // the host object lives as long as the process
#endif
#endif // Older public creation/refcounts stay original CPU code.
#if HAS_IDirectSound_GetCaps
HLE_STDCALL(IDirectSound_GetCaps, 2) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    return temp_recomp::PublishAudioCapabilities(g_audio_resources,g_ds!=0,
        [&](uint32_t offset,uint32_t value){W32(a[1]+offset,value);});
}
#endif
// Keep DirectSoundUseFullHRTF's recompiled body. It selects the CPU calculator
// table consumed by XACT's original shared 3D records, even with native output.
HLE_STDCALL(DirectSoundUseLightHRTF, 0) { return 0; }
HLE_STDCALL(IDirectSound_GetSpeakerConfig, 2) {
    W32(a[1], 0);  // DSSPEAKER_STEREO
    return 0;
}
HLE_STDCALL(IDirectSound_SetEffectData, 6) { return 0; }
HLE_STDCALL(IDirectSound_EnableHeadphones, 2) { return 0; }
HLE_STDCALL(IDirectSound_SetMixBinHeadroom, 3) { return 0; }
HLE_STDCALL(IDirectSound_CommitDeferredSettings, 1) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (auto& [obj, v] : g_voices) {
        if (v.mode_pending) {
            v.mode = v.pending_mode;
            v.mode_pending = false;
        }
    }
    return 0;
}
HLE_STDCALL(IDirectSound_SetDopplerFactor, 3) { return 0; }
HLE_STDCALL(IDirectSound_SetRolloffFactor, 3) { return 0; }
HLE_STDCALL(IDirectSound_SetDistanceFactor, 3) { return 0; }
HLE_STDCALL(IDirectSound_SetVelocity, 5) { return 0; }
HLE_STDCALL(IDirectSound_SetI3DL2Listener, 3) { return 0; }
HLE_STDCALL(IDirectSound_SetPosition, 5) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (int i = 0; i < 3; i++) g_listener[i] = F32(a[1 + i]);
    return 0;
}
HLE_STDCALL(IDirectSound_SetOrientation, 8) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (int i = 0; i < 3; i++) {
        g_front[i] = F32(a[1 + i]);
        g_top[i] = F32(a[4 + i]);
    }
    return 0;
}
#if HAS_IDirectSound_SetAllParameters
// (this, DS3DLISTENER, apply): position at +4, front at +0x1C, top at +0x28
HLE_STDCALL(IDirectSound_SetAllParameters, 3) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (int i = 0; i < 3; i++) {
        g_listener[i] = F32(R32(a[1] + 4 + i * 4));
        g_front[i] = F32(R32(a[1] + 0x1C + i * 4));
        g_top[i] = F32(R32(a[1] + 0x28 + i * 4));
    }
    return 0;
}
#endif
HLE_STDCALL(DirectSoundDoWork, 0) {
    std::vector<Done> done;
    {
        std::lock_guard<std::recursive_mutex> lock(g_lock);
        g_last_pump = std::chrono::steady_clock::now();
        done = g_done.Take();
    }
    Run(ctx, done);
    return 0;
}
// starts together every voice played or unpaused with the synch playback flag
HLE_STDCALL(IDirectSound_SynchPlayback, 1) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    for (auto& [obj, v] : g_voices) v.sync = false;
    PublishDirectSoundCursorProgress();
    return 0;
}

// Effects run on the console's DSP and are not reproduced.
// the descriptor keeps the image's effect list so the title finds its indices, every segment points at zeroed memory
static uint32_t EffectsDesc(const std::vector<uint8_t>& img, const char* name) {
    XDK_REQUIRE("dsound", XDK_KEY(EffectsImage_Skip0), XDK_KEY(EffectsImage_Skip1), XDK_KEY(EffectsImage_Desc));
    auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= img.size()) std::memcpy(&v, &img[o], 4); return v; };
    size_t t = XDK_EffectsImage_Desc + size_t(u32(XDK_EffectsImage_Skip0) + u32(XDK_EffectsImage_Skip1)) * 4;
    uint32_t count = std::min<uint32_t>(u32(t), 64);
    LOGI("dsound: effects image %s, %u effects", name, count);
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    const uint32_t desc_bytes=8+std::max(count,1u)*32;
    uint64_t total=AudioSystemBytes(desc_bytes);
    for(uint32_t i=0;i<count;++i)for(unsigned k=0;k<4;++k)
        total+=AudioSystemBytes(std::max(u32(t+8+i*32+k*8+4),0x40u));
    temp_recomp::AudioResourceLease resources;
    if(!resources.try_replace(g_audio_resources,{0,0,0,total}))return 0;
    std::vector<uint32_t> allocated;allocated.reserve(1+count*4);
    try {
    uint32_t desc = mem::AllocSystem(desc_bytes);
    if(!desc)return 0;
    allocated.push_back(desc);
    W32(desc, count);
    W32(desc + 4, u32(t + 4));
    for (uint32_t i = 0; i < count; i++) {
        size_t m = t + 8 + i * 32;
        uint32_t d = desc + 8 + i * 32;
        for (int k = 0; k < 4; k++) {
            uint32_t size = u32(m + k * 8 + 4);
            uint32_t seg = mem::AllocSystem(std::max(size, 0x40u));
            if(!seg){for(auto block:allocated)mem::FreeSystem(block);return 0;}
            allocated.push_back(seg);
            std::memset(HostPtr(seg), 0, std::max(size, 0x40u));
            W32(d + k * 8, seg);
            W32(d + k * 8 + 4, size);
        }
    }
    // Existing descriptors remain runtime-owned; retain their actual guest-pool
    // charge for the same lifetime rather than reporting those allocations free.
    g_audio_effect_resources.push_back(std::move(resources));
    return desc;
    }catch(...){for(auto block:allocated)mem::FreeSystem(block);throw;}
}

HLE_STDCALL(XAudioDownloadEffectsImage, 4) {
    std::string name = ReadCString(a[0]);
    std::vector<uint8_t> img;
    if (a[2] & 1) {
        for (auto& sec : g_image->sections)
            if (sec.name == name) img.assign(static_cast<uint8_t*>(HostPtr(sec.va)), static_cast<uint8_t*>(HostPtr(sec.va)) + sec.vsize);
    } else {
        ReadGameFile(name, img);
    }
    uint32_t desc = EffectsDesc(img, name.c_str());
    if(!desc)return 0x8007000Eu;
    if (a[3]) W32(a[3], desc);
    return 0;
}

// (this, image, size, location, descriptor out): the title loaded the image itself
#if XDK_DSound_RecordVersion != 3925 || TEMP_RECOMP_AUDIO_GP
HLE_STDCALL(IDirectSound_DownloadEffectsImage, 5) {
#if TEMP_RECOMP_AUDIO_GP
    return InstallGpImage3925(ctx, a);
#else
    std::vector<uint8_t> img(static_cast<uint8_t*>(HostPtr(a[1])), static_cast<uint8_t*>(HostPtr(a[1])) + a[2]);
    uint32_t desc = EffectsDesc(img, "from memory");
    if(!desc)return 0x8007000Eu;
    if (a[4]) W32(a[4], desc);
    return 0;
#endif
}
#endif
#if TEMP_RECOMP_AUDIO_GP
#include "audio_gp_bindings_3925.inc"
#endif
// (this, effect, offset, data, size): SetEffectData keeps nothing, so effect memory reads as zero
HLE_STDCALL(IDirectSound_GetEffectData, 5) {
    if (a[3]) std::memset(HostPtr(a[3]), 0, a[4]);
    return 0;
}
HLE_STDCALL(IDirectSound_CommitEffectData, 1) { return 0; }
// (this, DSOUTPUTLEVELS out, reset peaks): 16 dwords of meters, silent
HLE_STDCALL(IDirectSound_GetOutputLevels, 3) {
    if (a[1]) std::memset(HostPtr(a[1]), 0, 64);
    return 0;
}

// buffers

#if XDK_DSound_RecordVersion != 3925
HLE_STDCALL(DirectSoundCreateBuffer, 2) { return NewBuffer(a[0], a[1]); }
HLE_STDCALL(IDirectSound_CreateSoundBuffer, 4) { return NewBuffer(a[1], a[2]); }
#endif

#define BUFFER(name, nargs)                                 \
    static uint32_t buf_##name(Voice& v, const Args& a);    \
    HLE_STDCALL(IDirectSoundBuffer_##name, nargs) {         \
        std::lock_guard<std::recursive_mutex> lock(g_lock); \
        Voice* v = Find(a[0]);                              \
        if (!v) return 0x80004005u;                        \
        const auto status = buf_##name(*v, a);              \
        if constexpr (std::string_view(#name) != "GetCurrentPosition") \
            PublishDirectSoundCursorProgress();             \
        return status;                                     \
    }                                                       \
    static uint32_t buf_##name([[maybe_unused]] Voice& v, [[maybe_unused]] const Args& a)

static uint32_t ReleaseBufferVoice(uint32_t obj) {
    return temp_recomp::ReleaseAudioRouteOwner(obj, Find, [](uint32_t object, const Voice& voice) {
        if (voice.output)
            --g_route_edges;
        if (voice.owned)
            mem::FreeContiguous(voice.owned);
        g_voices.erase(object);
        mem::FreeSystem(object);
    });
}
#include "audio_device_3925.inc"
#include "audio_buffer_3925.inc"
#if XDK_DSound_RecordVersion != 3925
BUFFER(Release, 1) {return ReleaseBufferVoice(v.obj);}
#if HAS_IDirectSoundBuffer_AddRef
BUFFER(AddRef, 1) { return ++v.refs; }
#endif
#endif
BUFFER(Unlock, 5) {
    v.adpcm.Invalidate();
    return 0;
}
BUFFER(SetBufferData, 3) {
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    if (v.spatial && IsMixInput(v)) return 0x88780032u;
#endif
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer)return SetBufferData3925(v,a[1],a[2]);
#endif
    const auto status=SetNativeAudioBufferData(v,a[1],a[2]);
    if (!status) {
        v.resume_frame = 0;
        v.adpcm.Invalidate();
    }
    return status;
}
BUFFER(Play, 4) {
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    if (v.spatial && IsMixInput(v)) {
        StartGpSpatial(a.ctx, v);
        v.looping = a[3] & 1;
        return 0;
    }
#endif
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer&&(!v.data||!v.bytes))throw std::invalid_argument("Older native playback requires initialized audio data");
#endif
    RequireCalculatedPlayback(v);
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer){
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
        // The original starts its mix-input device voice with the source.
        if (v.output) StartGpSpatial(a.ctx, *Find(v.output));
        const bool playing = v.playing;
        if (v.spatial) StartGpSpatial(a.ctx, v);
#else
        const bool playing = v.playing;
#endif
        if(!playing)v.pos=FramesOf(v,v.resume_frame);
        v.resume_frame=0;v.release_remaining=0;v.playing=true;v.looping=a[3]&1;v.sync=false;
        return 0; // The older Play uses only bit0.
    }
#endif
    if(!UpdateAudioResources(v,true))return 0x88780032u;
    v.resume_frame = 0;
    v.release_remaining = 0;
    if (!v.playing || v.envelope.Releasing()) v.envelope.Start();
    v.playing = true;
    v.looping = a[3] & 1;
    if (a[3] & 2) v.pos = 0;
    v.sync = a[3] & 4;
    return 0;
}
// (this, reference time low, reference time high, flags): Play with a scheduled
// start time. The game passes time 0 (play now); a future time plays now too,
// the scheduling offset is not reproduced. Flags share Play's low bits.
BUFFER(PlayEx, 4) {
    RequireCalculatedPlayback(v);
    if(!UpdateAudioResources(v,true))return 0x88780032u;
    v.resume_frame = 0;
    v.release_remaining = 0;
    if (!v.playing || v.envelope.Releasing()) v.envelope.Start();
    v.playing = true;
    v.looping = a[3] & 1;
    if (a[3] & 2) v.pos = 0;
    v.sync = a[3] & 4;
    return 0;
}
static uint32_t StopBuffer(Voice& v) {
#if TEMP_RECOMP_AUDIO_GP_SPATIAL
    if (v.spatial && IsMixInput(v)) {
        v.playing = false;
        return 0;
    }
#endif
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer){if(v.playing)v.resume_frame=BufferPlayCursor3925(v);v.playing=false;v.release_remaining=0;return 0;}
#endif
    v.resume_frame=uint32_t(v.pos);
    v.playing = false;
    v.release_remaining = 0;
    ReleaseDeferredAudioHardware(v);
    return 0;
}
BUFFER(Stop, 1) { return StopBuffer(v); }
// (this, time low, time high, flags). The native voice currently implements
// the SDK's default, unconfigured envelope (zero release rate). A requested
// release stays playing until the audio thread retires its silent quantum.
BUFFER(StopEx, 4) {
    if(a[1]||a[2]||(a[3]&~3u)) {
        LOGE("dsound: unsupported scheduled/envelope stop: time %08X:%08X, flags %08X",a[2],a[1],a[3]);
        throw std::invalid_argument("Native scheduled buffer stop or unknown flags are unsupported");
    }
#if XDK_DSound_RecordVersion == 3925
    // Without flags the original forwards to the plain stop. Its release phase is not reproduced.
    if (a[3]) throw std::invalid_argument("Older envelope buffer stop is unsupported");
    return StopBuffer(v);
#endif
    if(a[3]&1u) {
        if(v.playing) {
            if((a[3]&2u)&&v.looping) {
                v.looping=false;
                v.pos=0;
                v.resume_frame=0;
                v.adpcm.Invalidate();
            }
            if(v.envelope.Release())return 0;
            v.release_remaining=32;
        }
        return 0;
    }
    v.playing = false;
    v.resume_frame=uint32_t(v.pos);
    v.release_remaining = 0;
    ReleaseDeferredAudioHardware(v);
    return 0;
}
// (this, mode): 1 pauses, 2 pauses until IDirectSound_SynchPlayback, 0 resumes.
// Wired from the guest's xtlid 0xB0057 entry, whose original code forwards the
// mode to the buffer's inner object; on a host buffer object that inner
// pointer is null and the guest code faults reading it.
BUFFER(Pause, 2) {
    v.paused = a[1] == 1;
    v.sync = a[1] == 2;
    return 0;
}
// (this, start, length) in bytes, 0 length plays to the end. The loop becomes the whole region.
BUFFER(SetPlayRegion, 3) {
    if (a[1] > v.bytes || a[2] > v.bytes - a[1]) return 0x88780032u;  // DSERR_INVALIDCALL
    v.play_start = a[1];
    v.play_len = v.loop_len = a[2] ? a[2] : v.bytes - a[1];
    v.loop_start = 0;
    v.pos = 0;
    v.resume_frame = 0;
    v.adpcm.Invalidate();
    return 0;
}
BUFFER(SetLoopRegion, 3) {
#if XDK_DSound_RecordVersion == 3925
    if (v.original_buffer) return SetBufferLoopRegion3925(v, a[1], a[2]);
#endif
    if (a[1] > v.play_len || a[2] > v.play_len - a[1]) return 0x88780032u;
    v.loop_start = a[1];
    v.loop_len = a[2] ? a[2] : v.play_len - a[1];
    return 0;
}
BUFFER(GetStatus, 2) {
    W32(a[1], (v.playing ? 1u : 0u) | (v.playing && v.looping ? 4u : 0u));  // DSBSTATUS_PLAYING, DSBSTATUS_LOOPING
    return 0;
}
// Opt-in bounded evidence for cursor-contract bugs. Called under the existing
// voice lock; no playback state or guest bytes are changed by the trace.
void TraceBufferCursor(const X86Context& ctx,const Voice& v,uint32_t play,uint32_t write) {
    static const bool enabled=[] {
        const char* value=std::getenv("TEMP_RECOMP_TRACE_AUDIO_CURSOR");
        if(!value||!std::strcmp(value,"0"))return false;
        if(!std::strcmp(value,"1"))return true;
        throw std::invalid_argument("TEMP_RECOMP_TRACE_AUDIO_CURSOR must be0or1");
    }();
    static unsigned emitted=0;
    if(!enabled||emitted>=16384)return;
    ++emitted;
    LOGR("audio cursor trace: record %u caller %08X object %08X playing %u paused %u sync %u looping %u format %u channels %u bits %u align %u rate %u frequency %u pos %.9f data %08X bytes %u play_start %u play_len %u loop_start %u loop_len %u play_out %08X write_out %08X esi %08X edi %08X ebx %08X ebp %08X esp %08X",
        emitted,R32(ctx.esp),v.obj,unsigned(v.playing),unsigned(v.paused),unsigned(v.sync),unsigned(v.looping),unsigned(v.tag),unsigned(v.channels),unsigned(v.bits),unsigned(v.align),v.rate,v.freq,v.pos,v.data,v.bytes,v.play_start,v.play_len,v.loop_start,v.loop_len,
        play?R32(play):0,write?R32(write):0,ctx.esi,ctx.edi,ctx.ebx,ctx.ebp,ctx.esp);
    // Capture opaque source bytes at the same call, before the original caller
    // updates its counters. This follows the existing audio->backing lock order.
    // Unmapped registers are skipped; no game-specific offsets or writes.
    uint8_t source[256]{},stack[128]{};bool have_source=false,have_stack=false;
    {
        mem::BackingLease lease;
        if(ctx.esi&&lease.Contains(ctx.esi,sizeof(source))){std::memcpy(source,HostPtr(ctx.esi),sizeof(source));have_source=true;}
        if(ctx.esp&&lease.Contains(ctx.esp,sizeof(stack))){std::memcpy(stack,HostPtr(ctx.esp),sizeof(stack));have_stack=true;}
    }
    const auto encode=[](const uint8_t*data,size_t bytes,char*out){
        constexpr char digits[]="0123456789abcdef";
        for(size_t i=0;i<bytes;++i){out[i*2]=digits[data[i]>>4];out[i*2+1]=digits[data[i]&15];}out[bytes*2]=0;
    };
    char source_hex[513]{},stack_hex[257]{};encode(source,sizeof(source),source_hex);encode(stack,sizeof(stack),stack_hex);
    LOGR("audio cursor source: record %u esi %08X available %u bytes256 %s esp %08X available %u bytes128 %s",emitted,ctx.esi,unsigned(have_source),have_source?source_hex:"unmapped",ctx.esp,unsigned(have_stack),have_stack?stack_hex:"unmapped");
}
BUFFER(GetCurrentPosition, 3) {
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer){GetBufferPosition3925(v,a.ctx,a[1],a[2]);TraceBufferCursor(a.ctx,v,a[1],a[2]);return 0;}
#endif
    // The mixer advances after each sample and wraps before the next one. A
    // callback can therefore finish just beyond the loop end. Report the same
    // wrapped position without changing playback or waiting for another mix.
    double position = v.pos;
    if (v.playing && v.looping) {
        const uint32_t start = FramesOf(v, v.loop_start);
        const uint32_t end = FramesOf(v, v.loop_start + v.loop_len);
        if (end > start && position >= end)
            position = start + std::fmod(position - start, double(end - start));
    }
    uint32_t p = BytesOf(v, uint32_t(position));
    if (a[1]) W32(a[1], p);
    // A stopped buffer has no playback safety lead: both cursors report the
    // retained position, as the original XDK does for an inactive voice.
    if (a[2]) W32(a[2], !v.playing ? p : v.play_len ? (p + BytesOf(v, 64 * 4)) % v.play_len : 0);
    TraceBufferCursor(a.ctx,v,a[1],a[2]);
    return 0;
}
BUFFER(SetCurrentPosition, 2) {
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer){SetBufferPosition3925(v,a[1]);return 0;}
#endif
    v.pos = FramesOf(v, a[1]);
    v.resume_frame=uint32_t(v.pos);
    return 0;
}
BUFFER(Lock, 8) {
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer){LockBuffer3925(v,a);return 0;}
#endif
    uint32_t off = a[1], n = a[2];
    if (a[7] & 1) n = v.bytes;  // DSBLOCK_ENTIREBUFFER
    if (!v.bytes) return 0x80004005u;  // E_FAIL
    off %= v.bytes;
    uint32_t first = std::min(n, v.bytes - off);
    W32(a[3], v.data + off);
    W32(a[4], first);
    if (a[5]) W32(a[5], n > first ? v.data : 0);
    if (a[6]) W32(a[6], n > first ? n - first : 0);
    return 0;
}
BUFFER(SetVolume, 2) {
    v.volume = Db(int32_t(a[1]));
    v.volume_mb=int32_t(a[1]);
    PublishGpSpatialVolume(a.ctx, v);
    return 0;
}
BUFFER(SetFrequency, 2) {
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer){const auto hz=a[1]?a[1]:v.rate;v.freq=kernel::CallGuest(a.ctx,SYM(TEMP_DSoundFrequencyPitch),&hz,1);v.pitch_mode=true;return 0;}
#endif
    v.freq = a[1];
    v.pitch_mode = false;
    return 0;
}
// (this, pitch): signed 4.12 octaves from 48kHz, what SetFrequency computes from a rate
[[maybe_unused]] static void SetVoicePitch(Voice& v, uint32_t pitch) {
    v.freq = pitch;
    v.pitch_mode = true;
}
#if HAS_IDirectSoundBuffer_SetPitch
BUFFER(SetPitch, 2) { SetVoicePitch(v, a[1]); return 0; }
#endif
BUFFER(SetFilter, 2) { SetVoiceFilter(v, a[1]); return 0; }
#if HAS_IDirectSoundBuffer_SetLFO
BUFFER(SetLFO, 2) { SetOscillator(a[1]); return 0; }
#endif
#if HAS_IDirectSoundBuffer_SetEG
BUFFER(SetEG, 2) { SetEnvelope(v, a[1]); return 0; }
#endif
BUFFER(SetHeadroom, 2) {
    v.headroom = Db(-int32_t(a[1]));
    v.headroom_mb=a[1];
    PublishGpSpatialVolume(a.ctx, v);
    return 0;
}
#if XDK_DSound_RecordVersion == 3925
BUFFER(SetMixBinVolumes, 3) {
    SetBufferBinVolumes3925(v,a[1],a[2]);
    PublishGpSpatialVolume(a.ctx, v);
    return 0;
}
#else
BUFFER(SetMixBinVolumes, 2) {
    SetBinVolumes(v, a[1]);
    return 0;
}
#endif
BUFFER(SetMixBins, 2) {
#if XDK_DSound_RecordVersion == 3925
    if(v.original_buffer){SetBufferBins3925(v,a[1]);return 0;}
#endif
    SetBins(v, a[1]);
    return 0;
}
// The original SetMode updates the 3D record and commits unless DS3D_DEFERRED.
// Native buffers own Voice records, not the Xbox driver's private object tree.
static uint32_t SetVoiceMode(Voice& v, uint32_t mode, uint32_t apply) {
    if (mode > 2 || apply > 1) return 0x80070057u;
    v.pending_mode = mode;
    v.mode_pending = (apply != 0);
    if (!v.mode_pending) v.mode = mode;
    return 0;
}
BUFFER(SetMode, 3) { return SetVoiceMode(v, a[1], a[2]); }
BUFFER(SetMaxDistance, 3) {
    v.max_dist = F32(a[1]);
    return 0;
}
BUFFER(SetMinDistance, 3) {
    v.min_dist = F32(a[1]);
    return 0;
}
BUFFER(SetPosition, 5) {
    for (int i = 0; i < 3; i++) v.p[i] = F32(a[1 + i]);
    return 0;
}
BUFFER(SetVelocity, 5) { return 0; }
BUFFER(SetI3DL2Source, 3) { return 0; }
// Native 3D voices have no Doppler shift, as with SetVelocity above, and no sound cones.
#if HAS_IDirectSoundBuffer_SetConeAngles
BUFFER(SetConeAngles, 4) {
    if (a[1] < 360 || a[2] < 360) LOG_FIRST(1, "dsound: sound cones (%u, %u degrees) are not reproduced", a[1], a[2]);
    return 0;
}
#endif
#if HAS_IDirectSoundBuffer_SetConeOrientation
BUFFER(SetConeOrientation, 5) { return 0; }
#endif
#if HAS_IDirectSoundBuffer_SetConeOutsideVolume
BUFFER(SetConeOutsideVolume, 3) { return 0; }
#endif
#if HAS_IDirectSoundBuffer_SetDistanceFactor
BUFFER(SetDistanceFactor, 3) { return 0; }
#endif
#if HAS_IDirectSoundBuffer_SetDopplerFactor
BUFFER(SetDopplerFactor, 3) { return 0; }
#endif
#if HAS_IDirectSoundBuffer_SetRolloffFactor
BUFFER(SetRolloffFactor, 3) { return 0; }
#endif
// (this, DS3DBUFFER, apply): position at +4, distances at +0x34 and +0x38, mode at +0x3C
static void SetVoiceParameters(Voice& v, uint32_t parameters) {
    for (int i = 0; i < 3; i++) v.p[i] = F32(R32(parameters + 4 + i * 4));
    v.min_dist = F32(R32(parameters + 0x34));
    v.max_dist = F32(R32(parameters + 0x38));
    v.mode = R32(parameters + 0x3C);
    v.mode_pending = false;  // this legacy immediate setter supersedes a queued mode
}
BUFFER(SetAllParameters, 3) { SetVoiceParameters(v, a[1]); return 0; }
// (this, points, count, apply)
static void SetVoiceRolloff(Voice& v, uint32_t points, uint32_t count) {
    v.curve.clear();
    for (uint32_t i = 0; points && i < std::min<uint32_t>(count, 64); i++) v.curve.push_back(F32(R32(points + i * 4)));
}
BUFFER(SetRolloffCurve, 4) { SetVoiceRolloff(v, a[1], a[2]); return 0; }
static uint32_t SetOutputRoute(Voice& v,uint32_t target) {
    if(v.output==target)return 0;
    Voice* destination=target?Find(target):nullptr;
    if(target&&!destination)throw std::invalid_argument("Unknown native audio output destination");
    if(destination&&(!IsMixInput(*destination)||(destination->creation_flags&0x100000u)||
                     destination->channels!=1||destination->rate!=48000))
        throw std::invalid_argument("Native output destination requires a mono 48kHz mix-input or FX-input buffer");
    if(destination&&(v.channels!=1&&v.channels!=2))
        throw std::invalid_argument("Native routed source requires mono or stereo audio");
    if(destination&&v.is3d)
        throw std::invalid_argument("Native positional source routing is unsupported");
    // A held stream keeps its queued packets; the library stops one that plays first.
    if(v.stream&&!v.packets.empty()&&!v.paused&&!v.sync&&!v.held)
        throw std::invalid_argument("Native playing stream output reassociation is unsupported");
    temp_recomp::ValidateAudioRoute(v.obj, target, g_voices.size(), Find);
    if(destination)++destination->refs;  // retain the new owner before releasing the old
    const uint32_t previous=v.output;
    if(v.playing) {v.playing=false;v.pos=v.resume_frame;}
    v.release_remaining=0;
    if(previous) {
        unsigned kept=0;
        for(unsigned i=0;i<v.nbins;++i)if(v.bin[i]!=v.route_bin)v.bin[kept++]=v.bin[i];
        v.nbins=uint8_t(kept);v.bins_explicit=true;--g_route_edges;
    }
    v.output=target;
    v.route_bin=destination&&(destination->creation_flags&0x80000u)?destination->input_bin:31;
    if(destination) {
        ++g_route_edges;v.nbins=0;v.bins_explicit=true;EnsureRouteBins(v);
        // The SDK converts 1/channels to millibels for its mono mix input.
        v.bin_mb[v.route_bin]=v.channels==1?0:-602;
    }
    if(previous)ReleaseBufferVoice(previous);
    return 0;
}
BUFFER(SetOutputBuffer, 2) { return SetOutputRoute(v,a[1]); }
BUFFER(SetFormat, 2) {
    if(IsMixInput(v))throw std::invalid_argument("Native mix-input format reassignment is unsupported");
    if(!a[1])throw std::invalid_argument("Missing native sound buffer format");
    const uint32_t tag=R16(a[1]),channels=R16(a[1]+2),bits=R16(a[1]+14),align=R16(a[1]+12);
    if(!R32(a[1]+4)||(channels!=1&&channels!=2)||
       !((tag==1&&(bits==8||bits==16)&&align==channels*(bits/8))||
         (tag==0x69&&bits==4&&align==channels*36)))
        throw std::invalid_argument("Unsupported native sound buffer format");
    if(v.output&&channels!=v.channels)
        throw std::invalid_argument("Native routed source channel reassignment is unsupported");
    const AudioFormatSnapshot previous(v);
    ReadFormat(v, a[1]);
    if(!UpdateAudioResources(v,AudioHasHardware(v))){previous.restore(v);return 0x88780032u;}
    v.freq = 0;
    v.pitch_mode = false;
    v.adpcm.Invalidate();
    return 0;
}

// streams, the object carries the XDK's own vtable

static uint32_t NewStream(uint32_t desc, uint32_t out) {
    XDK_REQUIRE("dsound", XDK_KEY(CDirectSoundStream_Vtable), XDK_KEY(CDirectSoundStream_Vtable2),
                XDK_DATA(DSound_StreamVtable), XDK_DATA(DSound_StreamVtable2));
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    try { Start(); }
    catch (const audio::OutputError& error) { return error.status; }
    uint32_t obj = mem::AllocSystem(0x80);
    if(!obj)return 0x8007000Eu;
    std::memset(HostPtr(obj), 0, 0x80);
    W32(obj + XDK_CDirectSoundStream_Vtable, kStreamVtable);
    W32(obj + XDK_CDirectSoundStream_Vtable2, kStreamVtable2);
    Voice v;
    v.obj = obj;
    v.stream = true;
    v.account_resources=true;
    bool inserted=false;
    try {
    uint32_t flags = R32(desc);
    v.creation_flags=flags;
    v.max_packets = std::max<uint32_t>(R32(desc + 4), 1);
    ReadFormat(v, R32(desc + 8));
    v.callback = R32(desc + 12);
    v.context = R32(desc + 16);
    SetBins(v, R32(desc + 20));
    v.is3d = flags & 0x10;  // DSBCAPS_CTRL3D
    v.headroom = DefaultHeadroom(flags);
    InitializeCalculatedData(v,flags);
    if(!UpdateAudioResources(v,(flags&0x40000u)==0)){mem::FreeSystem(obj);return 0x88780032u;}
    inserted=g_voices.emplace(obj,std::move(v)).second;
    if(!inserted)throw std::logic_error("Native sound allocator reused a live stream");
    W32(out, obj);
    return 0;
    }catch(...){if(inserted)g_voices.erase(obj);mem::FreeSystem(obj);throw;}
}

HLE_STDCALL(DirectSoundCreateStream, 2) { return NewStream(a[0],a[1]); }
#if HAS_IDirectSound_CreateSoundStream
HLE_STDCALL(IDirectSound_CreateSoundStream, 4) {
    if(!a[0]||a[0]!=g_ds)return 0x80004005u;
    if(a[3])throw std::invalid_argument("Native audio stream aggregation is unsupported");
    return NewStream(a[1],a[2]);
}
#endif

#define STREAM(name, nargs)                                     \
    static uint32_t str_##name(Voice& v, const Args& a);        \
    HLE_STDCALL(CDirectSoundStream_##name, nargs) {             \
        uint32_t r;                                             \
        std::vector<Done> flushed;                              \
        {                                                       \
            std::lock_guard<std::recursive_mutex> lock(g_lock); \
            Voice* v = Find(a[0]);                              \
            r = v ? str_##name(*v, a) : 0x80004005u;            \
            flushed.swap(t_flushed);                            \
        }                                                       \
        Run(ctx, flushed);                                      \
        return r;                                               \
    }                                                           \
    static uint32_t str_##name([[maybe_unused]] Voice& v, [[maybe_unused]] const Args& a)

// the stream's callbacks still queued and those of its flushed packets, in order, go to the calling thread
static void FlushStream(Voice& v) {
    v.packets.ForEach([&](Packet& packet) { Complete(v, packet, kFlushed); });
    v.packets.clear();
    v.pos = 0;
    v.report_release = v.release_reported = false;
    g_done.TakeVoice(v.obj, t_flushed);
    Deactivate(v);
}

// Qualified older CPU-pool stream and base-voice adapters.
#include "audio_stream_3925.inc"

STREAM(AddRef, 1) { return uint32_t(++v.refs); }
STREAM(SetFormat, 2) {
    if(v.output&&(!a[1]||R16(a[1]+2)!=v.channels))
        throw std::invalid_argument("Native routed source channel reassignment is unsupported");
    const AudioFormatSnapshot previous(v);const bool hardware=AudioHasHardware(v);
    ReadFormat(v, a[1]);
    if(!UpdateAudioResources(v,hardware)){previous.restore(v);return 0x88780032u;}
    FlushStream(v);
    if(!UpdateAudioResources(v,hardware))throw std::logic_error("Native stream format lost reserved capacity");
    v.freq = 0;  // the XDK sets the pitch back to the new format's own rate
    v.pitch_mode = false;
    v.adpcm.Invalidate();
    return 0;
}
STREAM(Release, 1) {
    if (--v.refs > 0) return uint32_t(v.refs);
    FlushStream(v);
    uint32_t obj = v.obj;
    const uint32_t parent=v.output;
    if(parent)--g_route_edges;
    g_voices.erase(obj);
    mem::FreeSystem(obj);
    if(parent)ReleaseBufferVoice(parent);
    return 0;
}
STREAM(GetInfo, 2) {
    uint32_t info = a[1];
    W32(info, v.original_stream ? 0x15u : 0x3u);
    W32(info + 4, v.tag == 0x69 ? 36u * v.channels : v.align);
    W32(info + 8, 0);
    W32(info + 12, v.original_stream ? 2u*std::max(uint32_t(v.bits)*v.channels/8u*32u,uint32_t(v.align)) : 0u);
    return 0;
}
STREAM(GetStatus, 2) {
    uint32_t status = v.packets.size() < v.max_packets ? 1u : 0u;  // ready: it takes a packet
#if XDK_DSound_RecordVersion != 3925
    if (v.release_reported) status |= 0x80000;  // envelope complete
    if (v.active && !v.held) {
        const bool starved = v.packets.empty() && !v.ending;
        if (starved) status |= 0x60000;  // a starved stream is paused too
        else status |= v.paused || v.sync ? 0x20000 : 0x10000;
    }
#endif
    W32(a[1], status);
    return 0;
}
STREAM(Process, 3) {
    RequireCalculatedPlayback(v);
    uint32_t in = a[1];
#if XDK_DSound_RecordVersion == 3925
    if(v.original_stream)return ProcessStream3925(v,in);
#endif
    // Match GetStatus and the original free-packet list before reading input.
    if (v.packets.size() >= v.max_packets) return 0x88780032u;
    if (!in) return 0;
    Packet pk{R32(in), R32(in + 4), R32(in + 8), R32(in + 12), R32(in + 16)};
    const auto previous=v.resources.amounts();
    if(!UpdateAudioResources(v,true))return 0x88780032u;
    // Packets take no buffer pages: the original maps only buffers through
    // the page table GetCaps reports (DSOUND 5849 has one caller).
    uint32_t pages=0;
    if(v.account_resources&&!AudioBufferPages(pk.data,pk.size,pages)) {
        RestoreAudioResources(v,previous);return 0x8007000Eu;
    }
    bool queued=false;
    try {
        v.packets.push_back(std::move(pk));queued=true;
        auto& accepted=v.packets.back();
        if(accepted.completed_ptr)W32(accepted.completed_ptr,0);
        if(accepted.status_ptr)W32(accepted.status_ptr,kPacketPending);
    }catch(...){if(queued)v.packets.pop_back();RestoreAudioResources(v,previous);throw;}
    if (v.release_reported) return 0;
    if (!v.active && !v.held) v.envelope.Start();
    v.active = true;
    v.ending = false;
    return 0;
}
STREAM(Discontinuity, 1) {
    if (!v.packets.empty()) v.ending = true;
    else if (v.active) FlushStream(v);
    return 0;
}
STREAM(Flush, 1) {
    FlushStream(v);
    return 0;
}
STREAM(FlushEx, 4) {
    if (a[3] && (!v.active || v.held)) return 0;
    // DSSTREAMFLUSHEX_ENVELOPE, _ENVELOPE2: the packets play on until the release ends
    if (a[3] & 6) {
        v.report_release = (a[3] & 4) != 0;
        if (v.envelope.Release()) return 0;
    }
    FlushStream(v);
    v.release_reported = (a[3] & 4) != 0;
    return 0;
}
STREAM(Pause, 2) {
    if(v.original_stream&&a[1]>1)return 0;
    if (a[1] == 3) {  // DSSTREAMPAUSE_PAUSENOACTIVATE: an idle stream queues what it gets, a playing one resumes
        if (v.active && !v.held) v.paused = v.sync = false;
        else v.held = true;
        return 0;
    }
    if (a[1] == 0 && v.held) {
        v.held = false;
        if (v.active) v.envelope.Start();
    }
    v.paused = a[1] == 1;
    v.sync = a[1] == 2;
    return 0;
}
STREAM(SetVolume, 2) {
    v.volume = Db(int32_t(a[1]));
    v.volume_mb=int32_t(a[1]);
    return 0;
}
STREAM(SetFrequency, 2) {
    v.freq = a[1];
    v.pitch_mode = false;
    return 0;
}
STREAM(SetFilter, 2) { SetVoiceFilter(v, a[1]); return 0; }
// A custom envelope must never silently leave the default envelope active.
HLE_STDCALL(IDirectSoundStream_SetEG, 2) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Voice* v = Find(a[0]);
    if (!v) return 0x80004005u;
    SetEnvelope(*v, a[1]);
    return 0;
}
#if HAS_IDirectSoundStream_SetLFO
HLE_STDCALL(IDirectSoundStream_SetLFO, 2) { SetOscillator(a[1]); return 0; }
#endif
STREAM(SetHeadroom, 2) {
    v.headroom = Db(-int32_t(a[1]));
    v.headroom_mb=a[1];
    return 0;
}
STREAM(SetMixBinVolumes, 2) {
    SetBinVolumes(v, a[1]);
    return 0;
}
STREAM(SetMixBins, 2) {
    SetBins(v, a[1]);
    return 0;
}
#if HAS_CDirectSoundStream_SetOutputBuffer
STREAM(SetOutputBuffer, 2) { return SetOutputRoute(v,a[1]); }
#endif
STREAM(SetMaxDistance, 3) {
    v.max_dist = F32(a[1]);
    return 0;
}
STREAM(SetMinDistance, 3) {
    v.min_dist = F32(a[1]);
    return 0;
}
STREAM(SetPosition, 5) {
    for (int i = 0; i < 3; i++) v.p[i] = F32(a[1 + i]);
    return 0;
}
STREAM(SetVelocity, 5) { return 0; }
STREAM(SetI3DL2Source, 3) { return 0; }
// Streams of 5233 take the buffer's pitch, mode, parameter block and rolloff setters too.
#if HAS_CDirectSoundStream_SetPitch
STREAM(SetPitch, 2) { SetVoicePitch(v, a[1]); return 0; }
#endif
#if HAS_CDirectSoundStream_SetMode
STREAM(SetMode, 3) { return SetVoiceMode(v, a[1], a[2]); }
#endif
#if HAS_CDirectSoundStream_SetAllParameters
STREAM(SetAllParameters, 3) { SetVoiceParameters(v, a[1]); return 0; }
#endif
#if HAS_CDirectSoundStream_SetRolloffCurve
STREAM(SetRolloffCurve, 4) { SetVoiceRolloff(v, a[1], a[2]); return 0; }
#endif
