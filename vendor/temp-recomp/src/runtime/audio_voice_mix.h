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
// Native voice traversal and mixing adapted from the bundled DirectSound runtime.
#pragma once

#include "audio_pcm16_mix.h"
#include "audio_route_mix.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

namespace temp_recomp {

// Voice owns the playback cursor, format, regions, and ordered packet queue.
// Access resolves source bytes and adapts gain, pitch, completion, and resource
// ownership to the caller. The caller must keep voice state locked during mixing.
namespace audio_voice_detail {

enum class VoiceInput { Buffer, Stream, MixBus };

template<VoiceInput Input, bool Adpcm, class Access, class Voice>
void RenderVoiceInput(Voice& v, float* out, uint32_t frames, const float* mix_input, float* routed) {
    constexpr bool stream = Input == VoiceInput::Stream;
    constexpr bool mix = Input == VoiceInput::MixBus;
    float g[2][2];
    Access::ComputeLevels(v, g);
    float send[2];
    Access::ComputeSendLevels(v, send);
    if (v.release_remaining) {
        std::memset(g, 0, sizeof(g));
        send[0] = send[1] = 0;
    }
    if ((mix && !mix_input) || (v.release_remaining && !v.data && !stream && !mix)) {
        const bool releasing = v.release_remaining != 0;
        v.release_remaining = uint8_t(v.release_remaining - std::min<uint32_t>(frames, v.release_remaining));
        if (releasing && !v.release_remaining) {
            v.playing = false;
            Access::ReleasePendingVoice(v);
        }
        return;
    }
    const uint32_t base = v.data + v.play_start;
    const double step = Access::Step(v);
    // The caller keeps format and buffer regions fixed, and
    // a stream's front packet changes only when the mixer pops it below.
    uint32_t packet_frames = 0;
    uint32_t start = 0, end = 0;
    if (frames && !mix) {
        if constexpr (stream) {
            if (!v.packets.empty()) packet_frames = Access::Frames(v, v.packets.front().size);
        } else {
            start = v.looping ? Access::Frames(v, v.loop_start) : 0;
            end = Access::Frames(v, v.looping ? v.loop_start + v.loop_len : v.play_len);
        }
    }
    // Keep the cursor local between observations while the mixer holds
    // the voice lock. Publish it at completion boundaries and on exit.
    // Buffered playback benchmarks faster with the in-place cursor.
    constexpr bool use_local_position = stream || mix;
    double local_position = v.pos;
    double& position = use_local_position ? local_position : v.pos;
    // Integer-phase, unit-rate PCM stays on source frames across packet
    // boundaries and loop wraps. Leave the ADPCM decode lookahead intact.
    const bool interpolate = mix || Adpcm || step != 1.0 || std::trunc(position) != position;
    const bool batch_pcm16 = temp_recomp::kAudioPcm16Simd && !interpolate && !routed &&
        !v.release_remaining && v.tag == 1 && v.bits == 16 &&
        (v.channels == 1 || v.channels == 2) && v.align == v.channels * 2;
    auto mix_pcm_span = [&](uint32_t data, uint32_t frame, uint32_t last, uint32_t& index) {
        if (!batch_pcm16) return false;
        const uint32_t count = std::min(frames - index, last - frame) & ~3u;
        if (!count) return false;
        const auto* source = Access::ReadSource(data) + frame * v.align;
        if (v.channels == 1) temp_recomp::MixPcm16Block<1>(source, out + index * 2, count, g);
        else temp_recomp::MixPcm16Block<2>(source, out + index * 2, count, g);
        position += count;
        index += count;
        return true;
    };
    struct PublishPosition {
        double& output;
        const double& position;
        void Commit() const noexcept {
            if constexpr (use_local_position) output = position;
        }
        ~PublishPosition() { Commit(); }
    } publish{v.pos, position};
    for (uint32_t i = 0; i < frames;) {
        uint32_t f = uint32_t(position);
        float a, b, a1, b1;  // this frame and the next, interpolated between
        if constexpr (mix) {
            a = b = a1 = b1 = mix_input[i];
        } else if constexpr (stream) {
            while (!v.packets.empty() && f >= packet_frames) {
                auto pk = std::move(v.packets.front());
                v.packets.pop_front();
                pk.used = pk.size;
                publish.Commit();
                Access::CompletePacket(v, pk, 0);
                position -= packet_frames;
                f = uint32_t(position);
                if (!v.packets.empty()) packet_frames = Access::Frames(v, v.packets.front().size);
            }
            if (v.packets.empty()) {
                position = 0;
                Access::StreamEmpty(v);
                break;
            }
            auto& pk = v.packets.front();
            if (mix_pcm_span(pk.data, f, packet_frames, i)) continue;
            const auto current = Access::template ReadSample<Adpcm>(v, pk.data, f);
            a = current.left;
            b = current.right;
            if (interpolate) {
                if (f + 1 < packet_frames) {
                    const auto next = Access::template ReadSample<Adpcm>(v, pk.data, f + 1);
                    a1 = next.left;
                    b1 = next.right;
                } else if (v.packets.size() > 1) {
                    const auto next = Access::template ReadSample<Adpcm>(v, v.packets[1].data, 0);
                    a1 = next.left;
                    b1 = next.right;
                } else {
                    a1 = a;
                    b1 = b;
                }
            }
        } else {
            if (f >= end) {
                if (!v.looping || end <= start) {
                    v.playing = false;
                    v.release_remaining = 0;
                    position = 0;
                    publish.Commit();
                    Access::ReleasePendingVoice(v);
                    break;
                }
                position = start + std::fmod(position - start, double(end - start));
                f = uint32_t(position);
            }
            if (!v.data) break;
            if (mix_pcm_span(base, f, end, i)) continue;
            const auto current = Access::template ReadSample<Adpcm>(v, base, f);
            a = current.left;
            b = current.right;
            if (interpolate) {
                uint32_t next = f + 1 < end ? f + 1 : v.looping ? start : f;
                const auto following = Access::template ReadSample<Adpcm>(v, base, next);
                a1 = following.left;
                b1 = following.right;
            }
        }
        if (interpolate) {
            float t = float(position - f);
            a += (a1 - a) * t;
            b += (b1 - b) * t;
        }
        out[i * 2] += a * g[0][0] + b * g[1][0];
        out[i * 2 + 1] += a * g[0][1] + b * g[1][1];
        if (routed) routed[i] += a * send[0] + b * send[1];
        if constexpr (!mix) position += step;
        if (v.release_remaining && --v.release_remaining == 0) {
            v.playing = false;
            publish.Commit();
            Access::ReleasePendingVoice(v);
            break;
        }
        ++i;
    }
    if constexpr (stream) {
        if (!v.packets.empty()) {
            auto& packet = v.packets.front();
            packet.used = std::min(packet.size, Access::Bytes(v, uint32_t(position)));
        }
    }
}

}  // namespace audio_voice_detail

template<class Access, class Voice>
void RenderAudioVoice(Voice& v, float* out, uint32_t frames, const float* mix_input, float* routed) {
    using audio_voice_detail::RenderVoiceInput;
    using audio_voice_detail::VoiceInput;
    if (v.paused || v.sync || (!v.stream && !v.playing)) return;
    // The caller holds the voice lock, so the source kind is fixed for this call.
    if (v.stream) {
        // Configured or routed voices retain their pitch and routing checks.
        if (frames && v.packets.empty() && !v.output && !Access::HasCalculatedPitch(v)) {
            Access::StreamEmpty(v);
            return;
        }
        if (v.tag == 0x69)
            RenderVoiceInput<VoiceInput::Stream, true, Access>(v, out, frames, mix_input, routed);
        else
            RenderVoiceInput<VoiceInput::Stream, false, Access>(v, out, frames, mix_input, routed);
    } else if (Access::UsesMixBus(v)) {
        RenderVoiceInput<VoiceInput::MixBus, false, Access>(v, out, frames, mix_input, routed);
    } else if (v.tag == 0x69) {
        RenderVoiceInput<VoiceInput::Buffer, true, Access>(v, out, frames, mix_input, routed);
    } else {
        RenderVoiceInput<VoiceInput::Buffer, false, Access>(v, out, frames, mix_input, routed);
    }
}

// The caller initializes the stereo output buffer before mixing.
template<class Access, class Voices>
void MixAudioVoices(Voices& voices, float* output, uint32_t frames, bool has_routes) {
    using Voice = typename Voices::mapped_type;
    if (has_routes) {
        static thread_local AudioRouteMix<Voice> routes;
        routes.Render(voices, output, frames, Access::UsesMixBus, RenderAudioVoice<Access, Voice>);
    } else {
        for (auto& entry : voices)
            RenderAudioVoice<Access>(entry.second, output, frames, nullptr, nullptr);
    }
    for (uint32_t i = 0; i < frames * 2; ++i)
        output[i] = std::clamp(output[i], -1.0f, 1.0f);
}

}  // namespace temp_recomp
