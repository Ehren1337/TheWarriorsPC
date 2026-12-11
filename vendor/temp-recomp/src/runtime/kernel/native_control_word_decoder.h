#pragma once

#include "cpu/x86_ops.h"
#include "../captured_physical_write.h"
#include "../control_word_groups.h"
#include "../core/log.h"
#include "../guest_backing_lease.h"
#include "../guest_stack_access.h"
#include "../guest_write_quiescence.h"
#include "../host_write_exclusion.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>

namespace kernel {

inline bool ControlWordDecoderEnabled() noexcept {
    const auto* setting = std::getenv("TEMP_RECOMP_NATIVE_CONTROL_WORD_DECODER");
    return setting && setting[0] == '1' && setting[1] == '\0';
}

inline bool TraceControlWordDecoder() noexcept {
    static const bool enabled = std::getenv("TEMP_RECOMP_TRACE_CONTROL_WORD_DECODER") != nullptr;
    return enabled;
}

struct ControlWordDecoderBindings {
    uint32_t slot, buffers, cursor, allowance, window_units;
    uint32_t literal_return, match_return;
};

namespace control_word_decoder_detail {

struct Range {
    uint32_t address, bytes;
    uint64_t End() const noexcept { return uint64_t(address) + bytes; }
    bool Overlaps(Range b) const noexcept { return address < b.End() && b.address < End(); }
};

struct Window {
    Range input, output;
    uint32_t cursor, allowance, bytes;
    bool physical = false;
};

inline std::optional<Window> FindWindow(const X86Context& ctx, uint8_t* base,
                                       const mem::BackingLease& lease, GuestStackRange stack,
                                       ControlWordDecoderBindings bindings, uint32_t start,
                                       bool diagnose, const char*& failure) {
    const auto reject = [&](const char* reason) -> std::optional<Window> {
        failure = reason;
        return {};
    };
    const auto sp = ctx.esp;
    if (!stack || sp < stack.low || sp - stack.low < 8 || uint64_t(sp) + 0x2c > stack.high ||
        !lease.AllowsCommittedPrivate(sp - 8, 0x34, true)) return reject("stack");
    const Range frame{sp - 8, 0x34};
    const auto end = X86_MEM32(sp + 0x28);
    if (ctx.esi != X86_MEM32(sp + 0x24) || ctx.esi < start || end <= ctx.esi) return reject("output-bounds");
    const Range output{start, end - start};
    if (frame.Overlaps(output)) return reject("output-stack-alias");

    const Range cells[]{{bindings.slot, 4}, {bindings.buffers, 8}, {bindings.cursor, 4},
                        {bindings.allowance, 4}, {bindings.window_units, 4}};
    for (const auto cell : cells) {
        if (frame.Overlaps(cell) || output.Overlaps(cell) ||
            !lease.AllowsManagedPrivate(cell.address, cell.bytes, true)) return reject("reader-cells");
    }
    const uint32_t slot = X86_MEM32(bindings.slot);
    if (slot > 1) return reject("buffer-index");
    const uint32_t cursor = X86_MEM32(bindings.cursor);
    const uint32_t allowance = X86_MEM32(bindings.allowance);
    const uint64_t window = 40ull * X86_MEM32(bindings.window_units);
    // The original byte reader refills as soon as the cursor reaches the
    // window boundary, including when its last byte completes a group.
    if (window > UINT32_MAX || window <= uint64_t(cursor) + 1 || allowance == 0) return reject("refill");
    const uint64_t beginning = uint64_t(X86_MEM32(bindings.buffers + 4 * slot)) + cursor;
    constexpr uint32_t max_input = 64u << 10;
    const uint32_t bytes = std::min({allowance, uint32_t(window - cursor - 1), max_input});
    if (beginning + bytes > UINT32_MAX) return reject("input-bounds");
    const Range input{uint32_t(beginning), bytes};
    if (frame.Overlaps(input)) return reject("input-stack-alias");
    if (output.Overlaps(input)) return reject("input-output-alias");
    if (!lease.AllowsCommittedPrivate(input.address, input.bytes, false))
        return reject(diagnose && lease.ObservePhysicalAllocation(input.address, input.bytes)
                          ? "input-physical" : "input-access");
    for (const auto cell : cells)
        if (input.Overlaps(cell)) return reject("input-reader-alias");

    // A match can address 16 KiB of history and emit at most 34 bytes
    // from a two-byte token. Validate the touched slice, even for large assets.
    const uint32_t history = std::min(ctx.esi - start, 1u << 14);
    const uint32_t writable = std::min(end - ctx.esi, bytes * 17u);
    const Range touched{ctx.esi - history, history + writable};
    if (lease.AllowsCommittedPrivate(ctx.esi, writable, true)) {
        if (history && !lease.AllowsCommittedPrivate(touched.address, history, false))
            return reject("history-access");
        return Window{input, touched, cursor, allowance, uint32_t(window)};
    }
    // Input, reader cells and the frame have already been proved private.
    // Both views of this live physical allocation are disjoint from them.
    if (!lease.ObservePhysicalAllocation(touched.address, touched.bytes))
        return reject("output-access");
    if (history && !lease.AllowsPhysicalWrite(touched.address, history))
        return reject("physical-history-access");
    return Window{input, touched, cursor, allowance, uint32_t(window), true};
}

inline bool WritePhysical(const mem::BackingLease& lease,
                          const temp_recomp::HostWriteExclusion::CaptureLease& writer,
                          uint32_t destination, const uint8_t* source, uint8_t* output,
                          const temp_recomp::ResidentControlWordRun& plan) noexcept {
    struct Publication {
        const uint8_t* source;
        uint8_t* output;
        size_t groups;
    } publication{source, output, plan.groups};
    return mem::TryPublishCapturedPhysical(lease, writer, destination, uint32_t(plan.writes),
        [](void* arg) noexcept {
            const auto& write = *static_cast<const Publication*>(arg);
            temp_recomp::WritePlannedControlGroups(write.source, write.output, write.groups);
        }, &publication);
}

inline void Publish(X86Context& ctx, uint8_t* base, ControlWordDecoderBindings bindings,
                    const Window& window, const temp_recomp::ResidentControlWordRun& run) noexcept {
    const auto& last = run.last;
    const bool final_match = last.FinalTokenIsMatch();
    const auto cursor = window.cursor + uint32_t(run.reads);
    X86_MEM32(bindings.cursor) = cursor;
    X86_MEM32(bindings.allowance) = window.allowance - uint32_t(run.reads);
    ctx.eax = temp_recomp::ControlWordGroup::tokens;
    ctx.esi += uint32_t(run.writes);
    ctx.ecx = final_match ? 0 : cursor;
    ctx.edx = final_match ? last.match_high_byte << 8 : window.bytes;
    ctx.ebp = last.length_shift;
    ctx.edi = last.distance_mask;
    ctx.ebx = last.control << 30;
    X86_MEM32(ctx.esp + 0x10) = ctx.eax;
    X86_MEM32(ctx.esp + 0x1c) = last.distance_mask;
    X86_MEM32(ctx.esp + 0x24) = ctx.esi;
    if (run.last_match_distance) {
        X86_MEM32(ctx.esp + 0x14) = run.last_match_count;
        X86_MEM32(ctx.esp + 0x18) = run.last_match_distance;
        ctx.df = 0;
    }
    // Reproduce the final byte-reader call's guest stack stores.
    X86_MEM32(ctx.esp - 4) = final_match ? bindings.match_return : bindings.literal_return;
    X86_MEM32(ctx.esp - 8) = last.control << 29;
}

} // namespace control_word_decoder_detail

class ControlWordDecoderRun {
public:
    void Begin(uint32_t output, uint32_t end) noexcept {
        output_ = output;
        if (TraceControlWordDecoder()) {
            requested_ = end - output;
            begin_ = std::chrono::steady_clock::now();
        }
    }

    bool Advance(X86Context& ctx, uint8_t* base, ControlWordDecoderBindings bindings) {
        if (delay_) {
            --delay_;
            return false;
        }
        auto* host = mem::ActiveHostWriteExclusion();
        if (!host || !host->IsBoundCovering(base, uint64_t(1) << 32)) {
            ++busy_;
            delay_ = 31;
            return false;
        }
        const auto stack = GetOwnedGuestStack(ctx, base);
        const mem::BackingLease lease;
        const auto guest = temp_recomp::NativeGuestExecutionDomain().TryCapture();
        if (!guest) {
            ++busy_;
            delay_ = 31;
            return false;
        }
        const auto writer = host->TryCapture();
        if (!writer) {
            ++busy_;
            delay_ = 31;
            return false;
        }
        using namespace control_word_decoder_detail;
        const char* failure = "mapping";
        const bool diagnose = !failure_ && begin_ != std::chrono::steady_clock::time_point{};
        const auto window = lease.MappingToken().base == base
                                ? FindWindow(ctx, base, lease, stack, bindings, output_, diagnose, failure)
                                : std::nullopt;
        if (!window) {
            ++rejected_;
            if (!failure_) failure_ = failure;
            delay_ = 31;
            return false;
        }
        ++resident_;
        const auto source = std::span(base + window->input.address, window->input.bytes);
        const auto output = std::span(base + window->output.address, window->output.bytes);
        const auto produced = ctx.esi - window->output.address;
        const auto run = window->physical
            ? temp_recomp::PlanResidentControlGroups(source, output.size(), produced)
            : temp_recomp::DecodeResidentControlGroups(source, output, produced);
        if (!run.groups) return false;
        if (window->physical) {
            if (!WritePhysical(lease, writer, ctx.esi, source.data(), base + ctx.esi, run)) {
                ++physical_denials_;
                if (!failure_) failure_ = "physical-publication";
                delay_ = 31;
                return false;
            }
            physical_writes_ += uint32_t(run.writes);
        }
        Publish(ctx, base, bindings, *window, run);
        reads_ += uint32_t(run.reads);
        writes_ += uint32_t(run.writes);
        groups_ += uint32_t(run.groups);
        return true;
    }

    ~ControlWordDecoderRun() {
        if (begin_ == std::chrono::steady_clock::time_point{}) return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - begin_).count();
        static std::atomic<unsigned> sample{0};
        if (sample.fetch_add(1, std::memory_order_relaxed) < 2048)
            LOGR("native control word groups: resident %u busy %u rejected %u groups %u input %u output %u request %u ns %llu first_denial %s physical %u physical_denials %u",
                 resident_, busy_, rejected_, groups_, reads_, writes_, requested_,
                 static_cast<unsigned long long>(elapsed), failure_ ? failure_ : "none",
                 physical_writes_, physical_denials_);
    }

private:
    uint32_t output_ = 0, delay_ = 0, requested_ = 0;
    uint32_t resident_ = 0, busy_ = 0, rejected_ = 0;
    uint32_t reads_ = 0, writes_ = 0, groups_ = 0;
    uint32_t physical_writes_ = 0, physical_denials_ = 0;
    const char* failure_ = nullptr;
    std::chrono::steady_clock::time_point begin_{};
};

} // namespace kernel
