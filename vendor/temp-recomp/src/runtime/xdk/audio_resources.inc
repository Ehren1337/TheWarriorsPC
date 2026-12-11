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
// Moved from the project's bundled XboxXBERecomp runtime/xdk/audio_resources.inc.
// Native ownership behind the existing sound API. Caller holds g_lock.
// Accounting covers guest pool allocations and logical voice/page reservations;
// it does not measure C++ heap metadata or process/driver RAM.
using temp_recomp::AudioSystemBytes;
using temp_recomp::AudioBufferPages;

static temp_recomp::AudioBufferBacking AudioBacking(const Voice& voice) noexcept {
    return {voice.data, voice.bytes, voice.owned, voice.owned_bytes};
}
static temp_recomp::AudioBufferResourceKind AudioResourceKind(const Voice& voice) noexcept {
    return {voice.stream ? 0x80u : 0x40u, voice.channels, voice.stream,
            (voice.creation_flags & 0x2000u) != 0, (voice.creation_flags & 0x200010u) != 0};
}
static bool AudioHasHardware(const Voice& voice) {
    const auto held=voice.resources.amounts();return held.voices_2d||held.voices_3d;
}
static bool UpdateAudioResources(Voice& voice,bool hardware) {
    return !voice.account_resources || temp_recomp::ReserveAudioBuffer(g_audio_resources, voice.resources,
        g_audio_page_runs, voice.pages, AudioResourceKind(voice), AudioBacking(voice), hardware);
}
static void RestoreAudioResources(Voice& voice,temp_recomp::AudioResourceAmounts previous) {
    if(voice.account_resources&&!voice.resources.try_replace(g_audio_resources,previous))
        throw std::logic_error("Native sound resource rollback lost its owner");
}
static void ReleaseAudioHardware(Voice& voice) {
    if(!voice.account_resources)return;
    auto held=voice.resources.amounts();held.voices_2d=held.voices_3d=held.buffer_pages=0;
    if(!voice.resources.try_replace(g_audio_resources,held))
        throw std::logic_error("Native sound resource release failed");
    voice.pages.reset();
}
static void ReleaseDeferredAudioHardware(Voice& voice) {
    if(voice.creation_flags&0x40000u)ReleaseAudioHardware(voice);
}
struct AudioFormatSnapshot {
    uint16_t tag,channels,bits,align;uint32_t rate;
    explicit AudioFormatSnapshot(const Voice& v):tag(v.tag),channels(v.channels),bits(v.bits),align(v.align),rate(v.rate){}
    void restore(Voice& v)const{v.tag=tag;v.channels=channels;v.bits=bits;v.align=align;v.rate=rate;}
};
static uint32_t SetNativeAudioBufferData(Voice& voice, uint32_t data, uint32_t bytes) {
    const auto previous = AudioBacking(voice);
    const auto change = temp_recomp::ReplaceAudioBuffer(previous, data, bytes, AudioResourceKind(voice),
        AudioHasHardware(voice), g_audio_resources, voice.account_resources ? &voice.resources : nullptr,
        g_audio_page_runs, voice.account_resources ? &voice.pages : nullptr,
        [](uint32_t size) { return mem::AllocContiguous(size, 0, UINT32_MAX, 4); }, mem::FreeContiguous);
    using Result = temp_recomp::AudioBufferChange::Result;
    if (change.result == Result::Unchanged) return 0;
    if (change.result == Result::Capacity) return 0x88780032u;
    if (change.result == Result::Allocation) return 0x8007000Eu;
    voice.data = change.backing.data;
    voice.bytes = change.backing.bytes;
    voice.owned = change.backing.owned;
    voice.owned_bytes = change.backing.owned_bytes;
    if (previous.owned && previous.owned != voice.owned)
        mem::FreeContiguous(previous.owned);
    voice.play_len = voice.loop_len = bytes;
    voice.play_start = voice.loop_start = 0;
    voice.pos = 0;
    voice.adpcm.Invalidate();
    return 0;
}
