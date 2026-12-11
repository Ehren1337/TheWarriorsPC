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

#include "audio_resource_budget.h"
#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace temp_recomp {

inline constexpr uint32_t AudioGuestPageBytes = 4096;

inline uint64_t AudioSystemBytes(uint32_t bytes) noexcept {
    return std::max<uint64_t>((uint64_t(bytes) + 15) & ~uint64_t(15), 16);
}

inline uint64_t AudioContiguousBytes(uint32_t bytes) noexcept {
    return (uint64_t(bytes) + AudioGuestPageBytes - 1) & ~uint64_t(AudioGuestPageBytes - 1);
}

inline bool AudioBufferPages(uint32_t data, uint32_t bytes, uint32_t& pages) noexcept {
    if (uint64_t(data) + bytes > uint64_t(UINT32_MAX) + 1) return false;
    pages = bytes ? uint32_t(((data & (AudioGuestPageBytes - 1)) +
                             uint64_t(bytes) + AudioGuestPageBytes - 1) / AudioGuestPageBytes) : 0;
    return true;
}

inline bool AudioBufferPageRun(uint32_t data, uint32_t bytes, AudioPageRun& run) noexcept {
    uint32_t pages = 0;
    if (!AudioBufferPages(data, bytes, pages)) return false;
    run = {pages ? data & ~(AudioGuestPageBytes - 1) : 0u, pages};
    return true;
}

struct AudioBufferBacking {
    uint32_t data, bytes, owned, owned_bytes;
};

struct AudioBufferResourceKind {
    uint32_t object_bytes;
    uint16_t channels;
    bool stream, mix_input, spatial;
};

// A buffer's pages are a shared run (AudioPageRuns); its own lease holds no
// pages, so a lease change leaves the page check valid.
inline bool ReserveAudioBuffer(AudioResourceBudget& budget, AudioResourceLease& lease,
                               AudioPageRuns& runs, AudioPageRef& pages,
                               AudioBufferResourceKind kind, AudioBufferBacking backing,
                               bool hardware) {
    AudioResourceAmounts wanted{};
    wanted.allocated_bytes = AudioSystemBytes(kind.object_bytes) + AudioContiguousBytes(backing.owned_bytes);
    AudioPageRun run{};
    if (hardware) {
        const uint32_t slots = AudioVoiceSlots(kind.channels, kind.mix_input);
        (kind.spatial ? wanted.voices_3d : wanted.voices_2d) = slots;
        if (!kind.stream && !AudioBufferPageRun(backing.data, backing.bytes, run))
            return false;
    }
    if (!runs.can_replace(pages, run) || !lease.try_replace(budget, wanted)) return false;
    if (!runs.replace(pages, run)) throw std::logic_error("Native sound pages changed during a reservation");
    return true;
}

struct AudioBufferChange {
    enum class Result { Unchanged, Replaced, Capacity, Allocation };
    Result result;
    AudioBufferBacking backing;
};

template<class Voice, class FreeSystem, class FreeContiguous>
void ReleaseAudioBufferStorage(const Voice& voice, FreeSystem free_system, FreeContiguous free_contiguous) {
    if (!voice.owned) return;
    if (voice.owned_system)
        free_system(voice.owned);
    else
        free_contiguous(voice.owned);
}

// The original buffer detaches before allocating replacement storage. Its
// failed allocation leaves the new length visible and preserves the old loop
// region. The adapter validates borrowed guest spans before calling this.
template<class Voice, class Invalidate, class AllocateZeroed, class FreeSystem, class FreeContiguous>
uint32_t ReplaceLegacyAudioBuffer(Voice& voice, uint32_t data, uint32_t bytes,
                                  Invalidate invalidate, AllocateZeroed allocate_zeroed, FreeSystem free_system,
                                  FreeContiguous free_contiguous) {
    voice.playing = voice.paused = voice.sync = false;
    voice.release_remaining = 0;
    voice.pos = 0;
    voice.resume_frame = 0;
    invalidate();
    ReleaseAudioBufferStorage(voice, free_system, free_contiguous);
    voice.owned = voice.data = 0;
    voice.owned_system = false;
    voice.bytes = voice.play_len = bytes;
    if (bytes) {
        voice.data = data;
        if (!data) {
            const auto owned = allocate_zeroed(bytes);
            if (!owned) return 0x8007000eu;
            voice.data = voice.owned = owned;
            voice.owned_system = true;
        }
    }
    voice.play_start = voice.loop_start = 0;
    voice.loop_len = bytes;
    return 0;
}

// The voice lock covers this transaction. Allocate returns zero on exhaustion.
// The adapter publishes the successful backing before freeing its old owner.
template<class Allocate, class Free>
AudioBufferChange ReplaceAudioBuffer(AudioBufferBacking previous, uint32_t data, uint32_t bytes,
                                     AudioBufferResourceKind kind, bool hardware,
                                     AudioResourceBudget& budget, AudioResourceLease* lease,
                                     AudioPageRuns& runs, AudioPageRef* pages,
                                     Allocate&& allocate, Free&& free) {
    using Result = AudioBufferChange::Result;
    if (data == previous.data && bytes == previous.bytes)
        return {Result::Unchanged, previous};
    if (lease && previous.owned && data == previous.owned &&
        bytes > AudioContiguousBytes(previous.owned_bytes))
        return {Result::Capacity, previous};

    const uint32_t retained = data == previous.owned ? data : 0;
    AudioBufferBacking next{data, bytes, retained, retained ? previous.owned_bytes : (!data ? bytes : 0)};
    if (lease && !pages) throw std::logic_error("Native sound buffer has no page reference");
    const auto charge = lease ? lease->amounts() : AudioResourceAmounts{};
    const auto charged_run = pages ? pages->run() : AudioPageRun{};
    if (lease && !ReserveAudioBuffer(budget, *lease, runs, *pages, kind, next, hardware))
        return {Result::Capacity, previous};
    if (data || !bytes)
        return {Result::Replaced, next};

    const auto rollback = [&] {
        if (lease && (!lease->try_replace(budget, charge) || !runs.replace(*pages, charged_run)))
            throw std::logic_error("Native sound resource rollback lost its owner");
    };
    try {
        next.owned = next.data = allocate(bytes);
    } catch (...) {
        rollback();
        throw;
    }
    if (!next.owned) {
        rollback();
        return {Result::Allocation, previous};
    }

    // The provisional run at address zero has the page count of an aligned
    // allocation. Take the allocation's own run, which no other buffer shares.
    if (lease && hardware && !kind.stream &&
        !ReserveAudioBuffer(budget, *lease, runs, *pages, kind, next, true)) {
        rollback();
        free(next.owned);
        return {Result::Capacity, previous};
    }
    return {Result::Replaced, next};
}

}  // namespace temp_recomp
