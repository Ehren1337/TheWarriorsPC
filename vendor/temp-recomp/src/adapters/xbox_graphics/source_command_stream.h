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
// Source command loop carried forward from the bundled runtime/xdk/d3d8.cpp.
#pragma once

#include "../../render/xbox_method_packet.h"
#include "command_stream_cursor.h"
#include "source_command_envelope.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace xdk {

struct SourceCommandExtent {
    uint32_t begin, end, arena, arena_bytes;
};

// Traverse a published scratch extent and any validated command buffers
// reached from it. Host supplies the live device, publication and mapping
// services. Special records and admitted methods execute against that device.
template <class Host, class SpecialPacket, class ExecuteMethods>
void ConsumeSourceCommandStream(Host& host, SourceCommandExtent extent, uint32_t p,
                                SpecialPacket&& special_packet, ExecuteMethods&& execute_methods) {
    using Lease = typename Host::BackingLease;
    const uint32_t submitted_end = extent.end;
    uint32_t end = submitted_end;
    std::optional<CommandStreamCursor> routed;
    std::optional<typename Host::ConstantSpan> constant_body;
    for (; p + 4 <= end;) {
        uint32_t helper_end = end;
        const bool external = routed && !routed->Root(p);
        if (external) {
            Lease lease;
            helper_end = RoutedCommandEnvelopeEnd(
                p, end, [&](uint32_t address, uint32_t bytes) { return lease.Contains(address, bytes); });
        }
        bool direct_header = false;
        if constexpr (requires { host.CanReadDirectHeader(); })
            direct_header = host.CanReadDirectHeader();
        if (!direct_header) host.ReadReportData(p, 4);
        const uint32_t routing_word = direct_header ? host.ReadWord(p) : host.ReadRoutingWord(p);
        if (routing_word != TEMP_UNIFORM_RECORD_KIND && CommandStreamCursor::Control(routing_word)) {
            // Routed reads can reach beyond the admitted root interval.
            host.PrepareRoute();
            if (!routed)
                routed.emplace(extent.begin, submitted_end, extent.arena, extent.arena_bytes,
                               Host::kKernelDataBytes, Host::kPhysicalBytes);
            const auto from = p, head = routing_word;
            host.Trace("control", from, end, head);
            try {
                Lease lease;
                p = routed->Follow(
                    head, from, [&](uint32_t physical) { return host.VirtualFromPhysical(physical); },
                    [&](uint32_t target, uint32_t bytes) { return lease.Contains(target, bytes); });
            } catch (...) {
                if (host.TraceEnabled() && head != 0x20000) {
                    const auto raw_target = (head & 3) ? head & ~3u : head & 0x1ffffffcu;
                    const auto physical = host.PhysicalAddress(raw_target),
                               target = host.VirtualFromPhysical(physical);
                    Lease lease;
                    if (physical < Host::kPhysicalBytes && lease.Contains(target, 32))
                        for (unsigned word = 0; word < 8; ++word)
                            host.Trace("alias-candidate", target + word * 4, target + 32,
                                       host.ReadWord(target + word * 4));
                }
                host.DumpTrace();
                throw;
            }
            host.Trace("route", from, p, head);
            if (host.TraceEnabled() && p != submitted_end) {
                Lease lease;
                if (lease.Contains(p, 16))
                    for (unsigned word = 0; word < 4; ++word)
                        host.Trace("route-data", p + word * 4, p + 16, host.ReadWord(p + word * 4));
            }
            end = routed->Root(p) ? submitted_end : host.VirtualFromPhysical(0) + Host::kPhysicalBytes;
            if (constant_body && constant_body->jump == from && constant_body->jump_head == head &&
                constant_body->buffer == p && !routed->Root(p) &&
                host.ConsumeBorrowedConstants(*constant_body, *routed))
                p = constant_body->tail;
            constant_body.reset();
            if (p == submitted_end) break;
            continue;
        }
        // Only a control-word read can consume the native return view. An
        // ordinary packet, callback, report, or opaque record needs real bytes.
        if (!direct_header) host.ReadReturnData(p, 4);
        const auto boundary_head = direct_header ? routing_word : host.ReadWord(p);
        const auto boundary = ClassifySourcePacketBoundary(boundary_head, Host::kOlderPresentation, Host::kShortFence);
        const bool visibility_end = boundary == SourcePacketBoundary::VisibilityEnd;
        if (visibility_end) host.TraceVisibilityBoundary(p, helper_end);
        const bool close_before_drain = visibility_end && host.CloseVisibilityBeforeDrain();
        DrainAtSourcePacketBoundary(
            boundary, close_before_drain, [&] { return host.BatchesReturns(); },
            [&] { return host.UsesOwnedReturns(); },
            [&](const char* reason) { host.DrainLocalReturns(reason); },
            [&](const char* reason) { host.DrainReturns(reason); });
        // Re-read after the boundary drain: it can publish into this header.
        // Ordinary methods cannot enter any envelope reader. Keep the original
        // ordered probes together for special headers,including failed probes
        // that drain dependencies and thereby expose a different next header.
        const auto envelope_head = host.ReadWord(p);
        if constexpr (Host::kOlderPresentation) {
            if (IsSourcePresentationEnvelope3925(envelope_head)) {
                host.ReadReturnData(p, std::min<uint32_t>(helper_end - p, 48));
                if (const auto words = host.ProbePresentation(p, helper_end)) {
                    if (routed) routed->Consume(words);
                    p += words * 4;
                    continue;
                }
            }
        }
        if (const auto words = TrySourceCommandEnvelope(
                envelope_head, [&] { return host.ProbeCallback(p, helper_end); },
                [&] { return host.ProbeFence(p, helper_end); },
                [&] { return host.ProbeVisibility(p, helper_end, close_before_drain); },
                [&] { return host.ProbeReturnPatch(p, end, constant_body); })) {
            if (routed) routed->Consume(words);
            p += words * 4;
            continue;
        }
        if (special_packet(p, end, helper_end, external, envelope_head, routed)) continue;
        const MethodPacket packet{host.ReadWord(p)};
        const uint32_t head = packet.header;
        if (head && host.TraceEnabled()) host.Trace("packet", p, end, head);
        p += 4;
        if (!packet.Fits(end - p)) {
            host.ParseStop(p - 4, end, head);
            if (routed) {
                if (host.TraceEnabled()) {
                    Lease lease;
                    const uint32_t cursor = p - 4;
                    const uint32_t first = cursor >= 64 ? cursor - 64 : cursor;
                    for (uint32_t at = first; uint64_t(at) + 4 <= uint64_t(cursor) + 64; at += 4)
                        if (lease.Contains(at, 4)) host.TraceFailureWord(at);
                }
                host.DumpTrace();
                throw std::invalid_argument(
                    "Invalid command in routed source buffer:head=" + std::to_string(head) +
                    ",cursor=" + std::to_string(p - 4) + ",end=" + std::to_string(end));
            }
            break;
        } // anything but a method header
        if (external) {
            Lease lease;
            if (!lease.Contains(p - 4, 4 + packet.PayloadBytes()))
                throw std::invalid_argument("Unmapped routed command payload");
        }
        host.ReadReturnData(p, packet.PayloadBytes());
        if (routed) routed->Consume(packet.WordCount() + 1);
        execute_methods(packet, p, external);
        p += packet.PayloadBytes();
    }
    host.FinishReturns();
    if (routed) routed->Finish(p);
}

} // namespace xdk
