// Diagnostic-only source-boundary work. No guest addresses, opcodes or GPU state.
#pragma once
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
namespace temp_recomp {
enum class SourceGraphicsMetric : unsigned {
    Walks, OfferedWords, ConstantPackets, ConstantWords, AttributeWords,
    ImmediateDraws, UnknownWords, ParseStops, NativeConstantCalls,
    NativeConstantVectors, EndPushCalls, WalkNanoseconds,
    ConstantPackets4, ConstantPackets8, ConstantPackets12, ConstantPackets16,
    ConstantPackets20, ConstantPackets24, ConstantPackets28, ConstantPackets32,
    ConstantPackets64, ConstantPacketsOther, InlineFallbackCalls, InlineFallbackOver32,
    InlineNativeRewinds, NativeAttributeCalls, NativeAttributeWords, NativeAttributeRewinds, AttributeFallbackCalls, NativeAttributeActiveCalls, NativeAttributeEmittedVertices,
    SourceTimeWaitCalls, SourceResourceTimeWaitCalls, SourceTimeWaitKind2,
    SourceTimeWaitKind16, SourceTimeWaitOtherKinds, NativeResourceAccessCalls,
    ResourceAccessFallbackCalls, InlineNativeLargeCalls, HleImmediateDraws, HleImmediateVertices, HleImmediatePackedWords, NativeAttributePacketCalls, NativeAttributePacketWords, NativeAttributePacketFloat4, NativeAttributePacketFloat2, NativeAttributePacketUnorm8, NativeAttributePacketPosition3, NativeAttributePacketPosition4, ImmediateNativeLayouts, ImmediateSourceLayouts, NativeAttributePacketSint16x2, NativeAttributePacketSint16x4, TextureCaptureCalls, TextureStageHits, TextureStageMisses, TextureOtherStageHits, TextureQueuedHits, TextureQueuedEmpty, TextureQueuedCollision, TextureQueuedExpired, TextureQueuedChanged, TextureSnapshots, TextureSnapshotBytes, TextureResidentHits, NativeConstantBufferCalls, NativeConstantBufferPackets, NativeConstantBufferVectors, NativeConstantBufferWords, TextureResidentLookups, TextureResidentEmpty, TextureResidentCollision, TextureResidentShape, TextureResidentProofMissing, TextureResidentProofFailed, TextureResidentResourceExpired, TextureSnapshotTextureRecords, TextureSnapshotTextureBytes, TextureSnapshotTargetRecords, TextureSnapshotTargetBytes, TextureSnapshotTargetUploads, TextureSnapshotTargetUploadBytes, TextureSnapshotMixedUses, TextureSnapshotMixedBytes, TextureSnapshotPaletteRecords, TextureSnapshotPaletteBytes, TextureResidentPaletteChanged, TextureResidentPaletteHits, IndexedPrimitiveRuns, Count
};
constexpr unsigned kSourceGraphicsMetrics = unsigned(SourceGraphicsMetric::Count);
using SourceGraphicsSnapshot = std::array<uint64_t,kSourceGraphicsMetrics>;
inline std::array<std::atomic<uint64_t>,kSourceGraphicsMetrics> g_source_graphics{};
inline void RecordSourceGraphics(SourceGraphicsMetric metric,uint64_t value=1) {
    if(value)g_source_graphics[unsigned(metric)].fetch_add(value,std::memory_order_relaxed);
}
inline SourceGraphicsMetric ConstantPacketSizeMetric(uint32_t words) {
    if(words && words<=32 && !(words&3))
        return SourceGraphicsMetric(unsigned(SourceGraphicsMetric::ConstantPackets4)+words/4-1);
    return words==64 ? SourceGraphicsMetric::ConstantPackets64 : SourceGraphicsMetric::ConstantPacketsOther;
}
// Caller enables diagnostics. Size classification is not an admission reason.
inline void RecordInlineConstantFallback(uint32_t words) {
    RecordSourceGraphics(SourceGraphicsMetric::InlineFallbackCalls);
    if(words>32)RecordSourceGraphics(SourceGraphicsMetric::InlineFallbackOver32);
}
inline void RecordSourceTimeWait(uint32_t kind,bool recognized_resource_helper) {
    RecordSourceGraphics(SourceGraphicsMetric::SourceTimeWaitCalls);
    if(recognized_resource_helper)RecordSourceGraphics(SourceGraphicsMetric::SourceResourceTimeWaitCalls);
    RecordSourceGraphics(kind==2?SourceGraphicsMetric::SourceTimeWaitKind2:
        kind==16?SourceGraphicsMetric::SourceTimeWaitKind16:SourceGraphicsMetric::SourceTimeWaitOtherKinds);
}
inline SourceGraphicsSnapshot TakeSourceGraphics() {
    SourceGraphicsSnapshot result{};
    for(unsigned n=0;n<result.size();++n)result[n]=g_source_graphics[n].exchange(0,std::memory_order_relaxed);
    return result;
}
// One local accumulator per parser drain, published once per nonzero category.
// Disabled instantiation reads no clock, atomics, guest state or GPU data.
template<bool Enabled,class Clock=std::chrono::steady_clock>
class SourceGraphicsScope {

    SourceGraphicsSnapshot values_{};
    // A drain usually updates only a few categories. Publish them in index order.
    std::array<uint64_t, (kSourceGraphicsMetrics + 63) / 64> touched_{};

    typename Clock::time_point begin_{};
    bool timed_ = false;

    void Touch(unsigned index) {
        touched_[index / 64] |= uint64_t{1} << (index % 64);
    }
public:
    explicit SourceGraphicsScope(bool timed) {
        if constexpr (Enabled) {
            timed_ = timed;
            if (timed_) begin_ = Clock::now();
        }
    }
    void Add(SourceGraphicsMetric metric, uint64_t value = 1) {
        if constexpr (Enabled) {
            const auto index = unsigned(metric);
            values_[index] += value;
            Touch(index);
        }
    }
    void ConstantPacket(uint32_t words) {
        if constexpr (Enabled) {
            Add(SourceGraphicsMetric::ConstantPackets);
            Add(SourceGraphicsMetric::ConstantWords, words);
            Add(ConstantPacketSizeMetric(words));
        }
    }
    ~SourceGraphicsScope() {
        if constexpr (Enabled) {
            if (timed_) {
                const auto index = unsigned(SourceGraphicsMetric::WalkNanoseconds);
                values_[index] = uint64_t(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin_).count());
                Touch(index);
            }
            for (unsigned word = 0; word < touched_.size(); ++word) {
                auto bits = touched_[word];
                while (bits) {
                    const auto index = word * 64 + std::countr_zero(bits);
                    RecordSourceGraphics(SourceGraphicsMetric(index), values_[index]);
                    bits &= bits - 1;
                }
            }
        }
    }
};

// Normal command processing has no profiling state.
template<class Clock>
class SourceGraphicsScope<false, Clock> {
public:
    explicit SourceGraphicsScope(bool) noexcept {}
    void Add(SourceGraphicsMetric, uint64_t = 1) noexcept {}
    void ConstantPacket(uint32_t) noexcept {}
};


}
