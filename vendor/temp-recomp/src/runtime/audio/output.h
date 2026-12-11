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
#pragma once
#include <cstdint>
#include <functional>
#include <stdexcept>

namespace audio {

constexpr uint32_t kRate = 48000;
constexpr uint32_t kOutputBlockFrames = kRate / 100;
constexpr uint32_t kOutputQueueDepth = 3;

enum class SpeakerLayout : uint8_t { Stereo, Surround51 };

class OutputError:public std::runtime_error {
public:
    const uint32_t status;
    explicit OutputError(uint32_t value):std::runtime_error("Native XAudio2 output initialization failed"),status(value){}
};

// Returns after native output initialization succeeds; startup failures retain
// the actual platform HRESULT rather than publishing a usable device.
// The platform output pulls interleaved float frames in speaker-mask order.
void StartOutput(std::function<void(float* out, uint32_t frames)> render,
                 SpeakerLayout layout = SpeakerLayout::Stereo);

// The host calls this outside the mixer callback. It waits for the callback and
// native voice to release all PCM storage. A later session may start again.
void StopOutput();

// Real native 48kHz output progress, modulo 2^32, shared by the Xbox API and
// recognized inline loads. No elapsed-time substitute or submitted-frame count.
uint32_t SampleTime();

}  // namespace audio
