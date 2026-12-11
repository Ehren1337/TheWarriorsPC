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
// Carried forward from the project's bundled runtime/xdk/d3d8.cpp.
#pragma once

#include "../../render/native_source_fence_layout.h"
#include "../../render/native_source_fence_timeline.h"

namespace temp_recomp {

// The producer supplies recognized addresses, guest reads and journal access.
// The SDK decides when an envelope may advance the GPU marker timeline.
template<unsigned PacketWords, class Host>
uint32_t TrySubmitSourceFencePacket(uint32_t at, uint32_t end) {
    static_assert(PacketWords == 6 || PacketWords == 8);
    constexpr bool older = PacketWords == 6;
    constexpr unsigned packet_words = PacketWords;
    constexpr unsigned stamp_word = older ? 1 : 3;
    constexpr uint32_t head = older ? 0x41d70 : 0x4a310;
    if (end < at || end - at < packet_words * 4 || Host::ReadWord(at) != head) return 0;
    if (Host::BatchedReturns() || Host::OwnedReturns()) {
        Host::ReadReturnData(at, packet_words * 4);
        if (Host::ReadWord(at) != head) return 0; // Publication can replace the envelope.
    }

    std::array<uint32_t, packet_words> words;
    for (unsigned i = 0; i < packet_words; ++i) words[i] = Host::ReadWord(at + i * 4);
    bool matches;
    if constexpr (older) matches = xdk::SourceFencePacket3925(words);
    else matches = xdk::SourceFencePacket5849(words, at, Host::FenceControl());
    if (!matches) {
        if (Host::BatchedReturns()) Host::DrainReturns("opaque source fence envelope");
        return 0;
    }

    const auto layout = Host::Layout();
    if (!Host::ReportAddress() || Host::ReadDevice(layout.report) != Host::ReportAddress() ||
        Host::PrimitiveActive() || !Host::Backend())
        throw std::invalid_argument("Unsupported source fence submission context");
    const uint32_t stamp = words[stamp_word];
    Host::Trace(at, end, stamp, Host::SourceTime());
    try {
        bool batch = Host::BatchedReturns() && Host::Returns().Pending();
        if (batch) {
            Host::ReadReturnData(Host::ReportAddress(), 4);
            if (Host::Returns().Full() || Host::Timeline().Full())
                Host::DrainReturns("source fence capacity");
            batch = Host::Returns().Pending();
        }
        if (batch && Host::Visibility().Outstanding())
            throw std::logic_error("Mixed source publication ownership");
        const auto publication = batch ? Host::Returns().NextFencePublication()
                                       : Host::Visibility().SnapshotPublication();
        if (!batch && publication.progress) Host::ReportOrdinaryPublication();
        const auto marker = Host::Timeline().Submit(
            stamp, xdk::SourceFenceAdmissionTime(layout, stamp, Host::SourceTime()),
            *Host::Backend(), publication, Host::CompletePublication);
        if (batch) {
            Host::Returns().AppendFence(marker, publication, Host::PollFences);
            Host::ReportBatchedPublication();
        }
    } catch (...) {
        Host::Dump();
        throw;
    }
    Host::PublishPassed();
    return packet_words;
}

} // namespace temp_recomp
