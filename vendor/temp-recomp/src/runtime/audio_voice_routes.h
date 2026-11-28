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

#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace temp_recomp {

// Follow the live route under the caller's voice mutex before taking a
// reference to the destination. The owner may be a buffer or a stream.
template<class Find>
void ValidateAudioRoute(uint32_t owner, uint32_t target, std::size_t voice_count, Find&& find) {
    while (target) {
        if (target == owner || !voice_count)
            throw std::invalid_argument("Cyclic native audio output association");
        --voice_count;
        const auto* parent = find(target);
        if (!parent)
            throw std::invalid_argument("Native audio output ancestor is missing");
        target = parent->output;
    }
}

// The root's release result is visible to the Xbox caller. Ancestor
// releases only return the references held by the routes being retired.
// Retire may destroy the current voice, so take its next owner first.
template<class Find, class Retire>
uint32_t ReleaseAudioRouteOwner(uint32_t object, Find&& find, Retire&& retire) {
    const uint32_t root = object;
    for (;;) {
        auto* voice = find(object);
        if (!voice || voice->stream)
            throw std::invalid_argument("Native audio route reference owner is missing");
        if (--voice->refs > 0)
            return object == root ? uint32_t(voice->refs) : 0;
        const uint32_t parent = voice->output;
        retire(object, *voice);
        if (!parent)
            return 0;
        object = parent;
    }
}

} // namespace temp_recomp
