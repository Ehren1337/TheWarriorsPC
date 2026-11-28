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

#include "cpu/x86_ops.h"
#include "../core/log.h"
#include "../guest_stack_access.h"
#include "../guest_backing_lease.h"
#include "../decimal_page_plan.h"
#include "../plain_decimal64.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <emmintrin.h>
#include <optional>

namespace kernel {

// Generated from the matched CRT image. The live legacy parser reads these
// tables, including writable data, so a changed table keeps the original call.
struct PlainDecimalImage {
    uint32_t locale, point, ctype;
    uint32_t classification, format, positive, negative, jump;
    std::array<uint8_t,116> classification_bytes;
    std::array<uint8_t,24> format_bytes;
    std::array<uint8_t,168> positive_bytes;
    std::array<uint8_t,168> negative_bytes;
    std::array<uint8_t,48> jump_bytes;
};

inline bool NativePlainDecimalEnabled() noexcept {
    const char* value = std::getenv("TEMP_RECOMP_NATIVE_PLAIN_DECIMAL");
    return !value || (value[0] == '1' && value[1] == '\0');
}

namespace plain_decimal_detail {
template<size_t N>
inline __m128i TableDifference(const uint8_t* bytes, const std::array<uint8_t, N>& expected) {
    static_assert(N >= 16);
    const auto delta_at = [&](size_t offset) {
        return _mm_xor_si128(
            _mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes + offset)),
            _mm_loadu_si128(reinterpret_cast<const __m128i*>(expected.data() + offset)));
    };
    __m128i difference = _mm_setzero_si128();
    for (size_t offset = 0; offset + 16 <= N; offset += 16)
        difference = _mm_or_si128(difference, delta_at(offset));
    // An overlapping tail keeps both loads wholly within their tables.
    if constexpr (N % 16)
        difference = _mm_or_si128(difference, delta_at(N - 16));
    return difference;
}

// The fixed page plan has already admitted each table through the lease.
inline bool FixedTablesMatch(const uint8_t* base, const PlainDecimalImage& image) {
    auto difference = TableDifference(base + image.classification, image.classification_bytes);
    difference = _mm_or_si128(difference, TableDifference(base + image.format, image.format_bytes));
    difference = _mm_or_si128(difference, TableDifference(base + image.positive, image.positive_bytes));
    difference = _mm_or_si128(difference, TableDifference(base + image.negative, image.negative_bytes));
    difference = _mm_or_si128(difference, TableDifference(base + image.jump, image.jump_bytes));
    return _mm_movemask_epi8(_mm_cmpeq_epi8(difference, _mm_setzero_si128())) == 0xffff;
}

template<size_t N>
inline bool Matches(const mem::BackingLease& lease, const uint8_t* base, uint32_t address,
                    const std::array<uint8_t,N>& expected) {
    return lease.Contains(address,N) && !std::memcmp(base + address,expected.data(),N);
}

template<const PlainDecimalImage* Fixed>
inline std::optional<uint64_t> ReadOwnedPlainDecimal(X86Context& ctx, uint8_t* base,
        const PlainDecimalImage& image, uint32_t return_address, uint32_t& out, uint32_t& size) {
    if (ctx.df) return std::nullopt;
    const auto stack = GetOwnedGuestStack(ctx, base);
    if (!stack) return std::nullopt;
    constexpr uint32_t scratch = 512;
    const auto [low, high] = stack;
    if (ctx.esp < uint64_t(low) + scratch || uint64_t(ctx.esp) + 16 > high ||
        X86_MEM32(ctx.esp) != return_address) return std::nullopt;
    out = X86_MEM32(ctx.esp+4);
    const uint32_t input = X86_MEM32(ctx.esp+8);
    size = X86_MEM32(ctx.esp+12);
    const uint64_t output_end = uint64_t(out)+24;
    const uint64_t input_end = uint64_t(input)+size+1;
    if (!size || size > 17 || out < ctx.esp+16 || input < ctx.esp+16 ||
        output_end > high || input_end > high || (input < output_end && out < input_end)) return std::nullopt;

    const mem::BackingLease lease;
    if (!lease.Contains(ctx.esp-scratch,scratch+16) || !lease.Contains(input,size+1) ||
        !lease.Contains(out,24) || base[input+size]) return std::nullopt;
    if constexpr (Fixed != nullptr) {
        using temp_recomp::GuestSpan;
        constexpr auto plan = temp_recomp::PlanGuestPages(std::array{
            GuestSpan{Fixed->ctype, 4}, GuestSpan{Fixed->locale, 5}, GuestSpan{Fixed->point, 1},
            GuestSpan{Fixed->classification, Fixed->classification_bytes.size()},
            GuestSpan{Fixed->format, Fixed->format_bytes.size()},
            GuestSpan{Fixed->positive, Fixed->positive_bytes.size()},
            GuestSpan{Fixed->negative, Fixed->negative_bytes.size()},
            GuestSpan{Fixed->jump, Fixed->jump_bytes.size()}});
        if (&image != Fixed || !temp_recomp::VerifyGuestPages<plan>(lease)) return std::nullopt;
    } else if (!lease.Contains(image.ctype,4) || !lease.Contains(image.locale,5)) {
        return std::nullopt;
    }
    if (X86_MEM32(image.locale) > 1 || X86_MEM8(image.point) != '.' ||
        X86_MEM32(image.ctype) != image.classification) return std::nullopt;
    if constexpr (Fixed != nullptr) {
        if (!FixedTablesMatch(base, image)) return std::nullopt;
    } else if (!Matches(lease,base,image.classification,image.classification_bytes) ||
               !Matches(lease,base,image.format,image.format_bytes) ||
               !Matches(lease,base,image.positive,image.positive_bytes) ||
               !Matches(lease,base,image.negative,image.negative_bytes) ||
               !Matches(lease,base,image.jump,image.jump_bytes)) {
        return std::nullopt;
    }
    return temp_recomp::ParsePlainDecimal64({reinterpret_cast<const char*>(base+input),size});
}
}  // namespace plain_decimal_detail

template<const PlainDecimalImage* Fixed = nullptr>
inline bool TryNativePlainDecimal(X86Context& ctx, uint8_t* base, const PlainDecimalImage& image,
                                  uint32_t return_address) {
    uint32_t out, size;
    const auto bits = plain_decimal_detail::ReadOwnedPlainDecimal<Fixed>(ctx,base,image,return_address,out,size);
    if (!bits) return false;
    X86_MEM32(out) = 0;
    X86_MEM32(out+4) = size;
    std::memcpy(base+out+16,&*bits,sizeof(*bits));
    ctx.eax = out;
    ctx.ecx = uint32_t(*bits >> 32);
    ctx.edx = uint32_t(*bits);
    ctx.esp += 4;
    [[maybe_unused]] static const bool reported = [] {
        LOGR("native plain decimal: parsed a stack-owned CRT token");
        return true;
    }();
    return true;
}

}  // namespace kernel
