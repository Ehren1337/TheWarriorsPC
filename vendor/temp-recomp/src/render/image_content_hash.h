#pragma once

#include "content_hash.h"

#include <cstddef>
#include <cstdint>

#if defined(_WIN32) && defined(__clang__) && defined(_M_X64) && !defined(__AVX2__)
#ifndef NOMINMAX
#define NOMINMAX
#define TEMP_RECOMP_UNDEF_NOMINMAX
#endif
#include <windows.h>
#ifdef TEMP_RECOMP_UNDEF_NOMINMAX
#undef NOMINMAX
#undef TEMP_RECOMP_UNDEF_NOMINMAX
#endif
#ifdef PF_AVX2_INSTRUCTIONS_AVAILABLE
#define TEMP_RECOMP_IMAGE_HASH_AVX2 1
#endif
#endif

namespace temp_recomp {

#ifdef TEMP_RECOMP_IMAGE_HASH_AVX2
[[gnu::target("avx2"), gnu::noinline]]
inline uint64_t ImageContentHashLongAvx2(const void* data, size_t bytes) noexcept {
    return XXH3_hashLong_64b_internal(data, bytes, XXH3_kSecret, sizeof(XXH3_kSecret),
                                    XXH3_accumulate_avx2, XXH3_scrambleAcc_avx2);
}
#endif

inline uint64_t ImageContentHash(const void* data, size_t bytes) noexcept {
#ifdef TEMP_RECOMP_IMAGE_HASH_AVX2
    // The baseline xxHash handles short inputs. Long inputs still use the
    // same XXH3 digest and secret, with the wider accumulator on capable hosts.
    if (bytes >= 4096) {
        static const bool avx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != FALSE;
        if (avx2) return ImageContentHashLongAvx2(data, bytes);
    }
#endif
    return XXH3_64bits(data, bytes);
}

} // namespace temp_recomp
#ifdef TEMP_RECOMP_IMAGE_HASH_AVX2
#undef TEMP_RECOMP_IMAGE_HASH_AVX2
#endif
