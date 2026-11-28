#pragma once

#if defined(_WIN32) && TEMP_RECOMP_GUEST_EXECUTION_TRACKING && TEMP_RECOMP_NATIVE_PACKED_VERTEX_BATCHES

#include "../captured_physical_write.h"
#include "../guest_memory_layout.h"
#include "../guest_stack_access.h"
#include "../guest_write_quiescence.h"
#include "../physical_alias_span.h"
#include "../signed_vertex_quantization.h"
#include "native_unit_remainder.h"

#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>

namespace kernel {

struct PackedVertexBatchBindings {
    uint32_t vertex, call_return, normal_return, truncate_return, uv_return, uv_truncate_return;
    uint32_t scale, zero, one;
    UnitRemainderBindings remainder;
};

inline bool NativePackedVertexBatchesEnabled() noexcept {
    const auto* value = std::getenv("TEMP_RECOMP_NATIVE_PACKED_VERTEX_BATCHES");
    return !value || value[0] != '0' || value[1] != '\0';
}

namespace packed_vertex_batch_detail {
inline constexpr uint32_t source_stride = 44, target_stride = 23;
inline constexpr uint32_t frame_below = 0x340, frame_above = 0x28;

inline bool FractionUV(uint32_t value) noexcept {
    const auto magnitude = value & 0x7fffffffu;
    return magnitude >= 0x00800000u && magnitude < 0x3f800000u;
}

using Raw = std::array<uint32_t,3>;
using Result = std::array<temp_recomp::SignedVertexQuantization,3>;
inline Result QuantizeNormals(const Raw& source) noexcept {
    Result result;
    const auto raw = _mm_setr_epi32(source[0], source[1], source[2], 0);
    const auto zero = _mm_setzero_si128();
    const auto magnitude = _mm_and_si128(raw, _mm_set1_epi32(0x7fffffff));
    const auto is_zero = _mm_cmpeq_epi32(magnitude, zero);
    const auto exponent_add = _mm_setr_epi32(9, 10, 10, 0);
    auto bits = _mm_add_epi32(raw, _mm_andnot_si128(is_zero, _mm_slli_epi32(exponent_add, 23)));
    __asm__ volatile("" : "+x"(bits));
    const auto scaled = _mm_castsi128_ps(bits);
    const auto integer = _mm_cvttps_epi32(_mm_round_ps(scaled, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC));
    const auto integral = _mm_cvtepi32_ps(integer);
    const auto difference = _mm_sub_ps(scaled, integral);
    const auto residue = _mm_blendv_ps(difference, scaled, _mm_castsi128_ps(_mm_cmpeq_epi32(integer, zero)));
    const auto scale = _mm_setr_epi32(512, 1024, 1024, 1);
    const auto clamped = _mm_max_epi32(_mm_sub_epi32(zero, scale),
                     _mm_min_epi32(integer, _mm_sub_epi32(scale, _mm_set1_epi32(1))));
    alignas(16) uint32_t scaled_bits[4], integral_bits[4], residue_bits[4], clamps[4];
    _mm_store_si128(reinterpret_cast<__m128i*>(scaled_bits), bits);
    _mm_store_si128(reinterpret_cast<__m128i*>(integral_bits), integer);
    _mm_store_si128(reinterpret_cast<__m128i*>(residue_bits), _mm_castps_si128(residue));
    _mm_store_si128(reinterpret_cast<__m128i*>(clamps), clamped);
    for (unsigned i = 0; i < result.size(); ++i) {
        const auto limit = i == 0 ? 512u : 1024u;
        result[i] = {limit, scaled_bits[i], int32_t(integral_bits[i]),
            double(std::bit_cast<float>(residue_bits[i])), residue_bits[i],
            clamps[i], clamps[i] & (limit*2 - 1)};
    }
    return result;
}

[[gnu::always_inline]] inline void PublishPackedGroup(
        X86Context& ctx, uint8_t* base, uint32_t sp, const Raw& inputs, const Result& values, const PackedVertexBatchBindings& binding) noexcept {
    const auto& first = values[0];
    const auto& second = values[1];
    const auto& third = values[2];

    const uint32_t frame1 = (sp - 60u) & ~15u;
    const uint32_t frame2 = (sp - 64u) & ~15u;
    const uint32_t frame3 = (sp - 68u) & ~15u;
    if (frame1 != frame3) {
        const auto& older = frame1 == frame2 ? second : first;
        X86_MEM64(frame1 + 16u) = uint64_t(int64_t(older.integer));
        X86_MEM32(frame1 + 24u) = older.scaled_bits;
    }
    X86_MEM64(frame3 + 16u) = uint64_t(int64_t(third.integer));
    X86_MEM32(frame3 + 24u) = third.scaled_bits;
    if (third.integer)
        X86_MEM32(frame3) = third.residue_bits;
    else if (frame2 == frame3 && second.integer)
        X86_MEM32(frame3) = second.residue_bits;
    else if (frame1 == frame3 && first.integer)
        X86_MEM32(frame3) = first.residue_bits;

    // Earlier pushes are overwritten by this final stack layout.
    const uint32_t packed_prefix = ((first.packed << 11u) | second.packed) << 11u;
    X86_MEM32(sp - 4u) = inputs[0];
    X86_MEM32(sp - 8u) = inputs[1];
    X86_MEM32(sp - 12u) = inputs[2];
    X86_MEM32(sp - 16u) = binding.normal_return;
    X86_MEM32(sp - 20u) = third.scale;
    X86_MEM32(sp - 24u) = ctx.esi;
    X86_MEM32(sp - 28u) = packed_prefix;
    X86_MEM32(sp - 32u) = binding.truncate_return;
    X86_MEM32(sp - 36u) = ctx.ebp;

    ctx.st[(ctx.top - 1u)&7u] = third.residue;
    ctx.st[(ctx.top - 2u)&7u] = double(third.integer);
    ctx.ecx = third.scale;
    ctx.edx = third.clamped;
    ctx.eax = third.packed;
    ctx.edi = packed_prefix;
    ctx.esp = sp - 12u;
}

[[gnu::always_inline]] inline void PackColorAndNormal(
    X86Context& ctx, uint8_t* base, const PackedVertexBatchBindings& binding) noexcept {
    const uint32_t outer_sp=ctx.esp;
    const uint32_t input=ctx.esi+16u, colors=ctx.ebx+15u;

    const uint32_t color0=X86_MEM32(input), color1=X86_MEM32(input+4u);
    const Raw inputs{X86_MEM32(input+16u), X86_MEM32(input+12u), X86_MEM32(input+8u)};
    const auto values = QuantizeNormals(inputs);

    const auto unscaled = _mm_castsi128_ps(_mm_setr_epi32(color0,color1,0,0));
    const auto multiplied = _mm_mul_pd(_mm_cvtps_pd(unscaled),_mm_set1_pd(255.0));
    const auto truncated = _mm_cvttpd_epi32(_mm_round_pd(multiplied,_MM_FROUND_TO_ZERO|_MM_FROUND_NO_EXC));
    const auto integral = _mm_cvtepi32_pd(truncated);
    const int32_t c0 = _mm_cvtsi128_si32(truncated), c1 = _mm_extract_epi32(truncated,1);
    const auto color_frame = (outer_sp-44u)&~15u;
    X86_MEM32(outer_sp-4u)=ctx.edi;
    X86_MEM32(color_frame+24u)=x87_store32(ctx,_mm_cvtsd_f64(_mm_unpackhi_pd(multiplied,multiplied)));
    X86_MEM64(color_frame+16u)=uint64_t(int64_t(c1));
    if (c0 || c1) {
        const auto residue=_mm_sub_pd(multiplied,integral);
        X86_MEM32(color_frame)=x87_store32(ctx,_mm_cvtsd_f64(c1 ? _mm_unpackhi_pd(residue,residue) : residue));
    }
    X86_MEM8(colors)=uint8_t(c0);
    X86_MEM8(colors+1u)=uint8_t(c1);
    PublishPackedGroup(ctx, base, outer_sp - 4u, inputs, values, binding);
}

[[gnu::always_inline]] inline void PackUnitUvs(
    X86Context& ctx, uint8_t* base, const PackedVertexBatchBindings& binding) noexcept {
    const auto sp = ctx.esp;
    const auto source = ctx.edi, dest = ctx.ebx;
    const uint32_t x = X86_MEM32(source), y = X86_MEM32(source+4u);
    const auto& uv_binding = binding.remainder;

    // Both nonzero normal inputs truncate to zero before the remainder.
    // With a divisor of one, the remainder has the same binary64 value.
    const auto values=_mm_cvtps_pd(_mm_castsi128_ps(_mm_setr_epi32(x,y,0,0)));
    const auto scaled=_mm_mul_pd(values,_mm_set1_pd(255.0));
    const auto integers=_mm_cvttpd_epi32(_mm_round_pd(scaled,_MM_FROUND_TO_ZERO|_MM_FROUND_NO_EXC));
    const int32_t a=_mm_cvtsi128_si32(integers), b=_mm_extract_epi32(integers,1);
    const auto low=[](__m128d lanes) { return _mm_cvtsd_f64(lanes); };
    const auto high=[](__m128d lanes) { return _mm_cvtsd_f64(_mm_unpackhi_pd(lanes,lanes)); };

    const auto rem_frame=sp-16u;
    X86_MEM32(sp-4u)=0;
    X86_MEM32(sp-8u)=ctx.esi;
    X86_MEM32(sp-12u)=binding.uv_truncate_return;
    X86_MEM32(rem_frame)=ctx.ebp;
    X86_MEM32(rem_frame-0x2d4u)=ctx.ebx;
    X86_MEM16(rem_frame-0xa4u)=ctx.fcw;
    if (X86_MEM32(uv_binding.save_mode)==0) {
        X86_MEMF64(rem_frame-0x86u)=high(values);
        X86_MEMF64(rem_frame-0x7eu)=1.0;
    }
    X86_MEM16(rem_frame-0xa2u)=0x133f;
    X86_MEM32(rem_frame-0x94u)=uv_binding.descriptor;
    ctx.fsw=uint16_t((ctx.fsw&~0x4700u)|((y>>31)?0x0600u:0x0400u));
    X86_MEM16(rem_frame-0xa0u)=uint16_t((ctx.fsw&~0x3800u)|(((ctx.top-2u)&7u)<<11));
    ctx.fsw&=uint16_t(~0x0400u);
    X86_MEM8(rem_frame-0x90u)=0;
    X86_MEM8(rem_frame-0x2c8u)|=3;
    X86_MEM32(rem_frame-0x2d8u)=uv_binding.status_return;
    if (X86_MEM32(uv_binding.status_mode)==0)
        X86_MEMF64(rem_frame-0x2d0u)=high(values);

    const auto integer_frame=(sp-48u)&~15u;
    X86_MEM32(integer_frame+24u)=x87_store32(ctx,high(scaled));
    X86_MEM64(integer_frame+16u)=uint64_t(int64_t(b));
    double last=high(scaled);
    if (a || b) {
        const auto fraction=_mm_sub_pd(scaled,_mm_cvtepi32_pd(integers));
        if (b) last=high(fraction);
        X86_MEM32(integer_frame)=x87_store32(ctx,b ? last : low(fraction));
    }
    X86_MEM8(dest)=uint8_t(a);
    X86_MEM8(dest+1u)=uint8_t(b);
    ctx.st[(ctx.top-1u)&7u]=last;
    ctx.st[(ctx.top-2u)&7u]=double(b);
    ctx.eax=uint32_t(b);
    ctx.edx=b<0 ? UINT32_MAX : 0;
    ctx.ecx=0;
    ctx.last_icall=uv_binding.leaf;
    const auto slot=uv_binding.descriptor+16u;
    ctx.cf=slot<uv_binding.descriptor;
    ctx.of=((slot^uv_binding.descriptor)&~uv_binding.descriptor)>>31;
    ctx.zf=slot==0;
    ctx.sf=slot>>31;
    ctx.pf=X86_PARITY(slot);
    ctx.esp=sp+4u;
}

inline bool SupportedValues(uint8_t* base, uint32_t source, uint32_t count) noexcept {
    const auto ordinary_color=[](uint32_t value) {
        const auto mag=value&0x7fffffffu;
        return !mag || (mag>=0x00800000u && mag<0x4b000000u);
    };
    for (unsigned i=0;i<count;++i) {
        const uint32_t p=source+i*44u;
        if (!ordinary_color(X86_MEM32(p+16u)) || !ordinary_color(X86_MEM32(p+20u)) ||
            !FractionUV(X86_MEM32(p+36u)) || !FractionUV(X86_MEM32(p+40u))) return false;
        for (unsigned lane=0;lane<3;++lane) {
            const auto raw=X86_MEM32(p+32u-lane*4u)&0x7fffffffu;
            const unsigned exp=raw>>23u;
            if (raw && (!exp || exp+(lane?10u:9u)>=158u)) return false;
        }
    }
    return true;
}

// Emulate the verified leaf's prologue and epilogue around the folded math.
// Intermediate registers overwritten by those folds are dead in this shape.
[[gnu::noinline]] inline void PackVertex(X86Context& ctx, uint8_t* base,
                                       const PackedVertexBatchBindings& binding) noexcept {
    const auto destination = X86_MEM32(ctx.esp + 4u);
    const auto source = X86_MEM32(ctx.esp + 8u);
    X86_PUSH32(ctx.ebx);
    X86_PUSH32(ctx.esi);
    ctx.ebx = destination;
    ctx.esi = source;
    std::memcpy(base + destination, base + source, 15u);

    PackColorAndNormal(ctx, base, binding);
    X86_MEM32(destination + 17u) = ctx.edi | ctx.eax;
    ctx.esp += 12u;
    ctx.edi = source + 36u;
    ctx.ebx = destination + 21u;
    X86_PUSH32(binding.uv_return);
    PackUnitUvs(ctx, base, binding);
    ctx.edi = X86_MEM32(ctx.esp);
    ctx.esi = X86_MEM32(ctx.esp + 4u);
    ctx.ebx = X86_MEM32(ctx.esp + 8u);
    ctx.esp += 16u;
}

inline bool ValidImageConstants(const mem::BackingLease& backing, uint8_t* base,
                                const PackedVertexBatchBindings& binding) {
    const auto& remainder = binding.remainder;
    return backing.Contains(binding.scale, 4) && backing.Contains(binding.zero, 4) &&
           backing.Contains(binding.one, 8) && backing.Contains(remainder.descriptor, 20) &&
           backing.Contains(remainder.classes, 16) && backing.Contains(remainder.save_mode, 4) &&
           backing.Contains(remainder.status_mode, 4) &&
           X86_MEM32(binding.scale) == 0x437f0000u && !X86_MEM32(binding.zero) &&
           X86_MEM64(binding.one) == 0x3ff0000000000000ull &&
           X86_MEM8(remainder.descriptor + 14u) != 5u && !X86_MEM8(remainder.classes + 8u) &&
           !X86_MEM8(remainder.classes + 12u) &&
           X86_MEM32(remainder.descriptor + 16u) == remainder.leaf;
}

struct Publication {
    X86Context& ctx;
    uint8_t* base;
    const PackedVertexBatchBindings& binding;
    uint32_t frame, source, target, count;

    static void Run(void* pointer) noexcept {
        auto& [ctx, base, binding, frame, source, target, count] =
            *static_cast<Publication*>(pointer);
        for (uint32_t vertex = 0; vertex < count; ++vertex) {
            const auto input = source + vertex * source_stride;
            const auto output = target + vertex * target_stride;
            ctx.edi = input;
            ctx.ebx = vertex;
            ctx.ebp = vertex * target_stride;
            X86_MEM32(frame - 4u) = source_stride;
            X86_MEM32(frame - 8u) = input;
            X86_MEM32(frame - 12u) = output;
            X86_MEM32(frame - 16u) = binding.call_return;
            ctx.esp = frame - 16u;
            PackVertex(ctx, base, binding);
        }
        ctx.esp = frame;
        ctx.edi = source + count * source_stride;
        ctx.ebp = count * target_stride;
        ctx.eax = ctx.ebx = count;
        ctx.edx = target_stride;
    }
};
} // namespace packed_vertex_batch_detail

// On success, eax is the original final count. The emitted caller restores
// its local compare flags as it transfers to the verified continuation.
inline bool TryPackNativeVertexBatch(X86Context& ctx, uint8_t* base,
                                    const PackedVertexBatchBindings& binding) {
    using namespace packed_vertex_batch_detail;
    const auto frame = ctx.esp;
    const auto stack = GetOwnedGuestStack(ctx, base);
    if (!stack || frame < stack.low || frame - stack.low < frame_below ||
        frame > stack.high || stack.high - frame < frame_above || ctx.ebx || ctx.ebp ||
        ctx.esi > UINT32_MAX - 18u || ctx.top > 7 || (ctx.fcw & 0xf20u) != 0xe20u ||
        !(_mm_getcsr() & 0x1000u))
        return false;

    auto* host = mem::ActiveHostWriteExclusion();
    if (!host || !host->IsBoundCovering(base, uint64_t(1) << 32)) return false;
    const mem::BackingLease backing;
    if (backing.MappingToken().base != base ||
        !backing.Contains(frame - frame_below, frame_below + frame_above) ||
        !backing.Contains(ctx.esi + 16u, 2) ||
        X86_MEM32(frame + 0x1cu) != binding.vertex || X86_MEM32(frame + 0x10u) != source_stride ||
        X86_MEM32(frame + 0x20u) != target_stride) return false;
    const auto guest = temp_recomp::NativeGuestExecutionDomain().TryCapture();
    if (!guest) return false;
    const auto writer = host->TryCapture();
    if (!writer) return false;

    const uint32_t count_address = ctx.esi + 16u;
    const uint32_t count = X86_MEM16(count_address);
    if (count < 12 || count > 64 ||
        (count_address < frame + frame_above && count_address + 2u > frame - frame_below))
        return false;
    const uint32_t source = ctx.edi, target = X86_MEM32(frame + 0x14u);
    const uint32_t source_bytes = count * source_stride, target_bytes = count * target_stride;
    const auto physical = temp_recomp::PhysicalAliasSpan::Make(
        mem::kContiguousBase, mem::kWriteCombineBase, mem::kPhysicalSize, target, target_bytes);
    using Relation = temp_recomp::PhysicalSpanRelation;
    if (!physical || physical->Compare(source, source_bytes) != Relation::Disjoint ||
        physical->Compare(count_address, 2) != Relation::Disjoint ||
        X86_MEM32(frame + 0x24u) != source ||
        !backing.ObservePhysicalAllocation(source, source_bytes) ||
        backing.PhysicalMappingToken(source, source_bytes).base != base ||
        !ValidImageConstants(backing, base, binding) || !SupportedValues(base, source, count))
        return false;
    // The retained physical source stays readable through either alias.
    // The publisher separately requires writable, unarmed destination pages.
    Publication publication{ctx, base, binding, frame, source, target, count};
    return mem::TryPublishCapturedPhysical(backing, writer, target, target_bytes,
                                           Publication::Run, &publication);
}

} // namespace kernel

#endif
