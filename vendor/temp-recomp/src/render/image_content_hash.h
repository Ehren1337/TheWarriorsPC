#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32) && defined(__clang__) && defined(_M_X64) && !defined(__AVX2__)
#include <windows.h>
#ifdef PF_AVX2_INSTRUCTIONS_AVAILABLE
#define XXH_DISPATCH_AVX2 1
#define XXH_TARGET_AVX2 __attribute__((target("avx2")))
#define XXH_ACC_ALIGN 32
#define TEMP_RECOMP_IMAGE_HASH_AVX2 1
#endif
#endif
#define XXH_INLINE_ALL
#if __has_include("../../vendor/xbox-dependencies/contrib/xxhash/xxhash.h")
#include "../../vendor/xbox-dependencies/contrib/xxhash/xxhash.h"
#else
#include "../../vendor/xbox-xbe-recomp/contrib/xxhash/xxhash.h"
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
#undef XXH_ACC_ALIGN
#undef XXH_TARGET_AVX2
#undef XXH_DISPATCH_AVX2
#endif
#undef XXH_INLINE_ALL
