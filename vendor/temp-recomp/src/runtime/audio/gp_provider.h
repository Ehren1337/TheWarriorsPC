// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <stddef.h>
#include <stdint.h>

// Development ABI for comparing a native 3925 audio session with a separately
// built GP reference. The SDK owns the shared scratch and the guest descriptor.
enum { TEMP_AUDIO_GP_ABI = 2, TEMP_AUDIO_GP_BINS = 32, TEMP_AUDIO_GP_FRAMES = 32,
       TEMP_AUDIO_GP_SPEAKERS = 6 };

typedef struct TempAudioGpProvider {
    uint32_t version;
    void* (*create)(uint8_t* scratch, size_t scratch_bytes);
    void (*destroy)(void* processor);
    // FL, FR, center, LFE, back left, back right. Each plane has 32 signed
    // 24-bit samples in the low bits of its words.
    int (*run_block)(void* processor, const uint32_t* bins, uint32_t* speaker_planes);
    int (*read_x)(void* processor, uint32_t byte_offset, uint8_t* output, size_t bytes);
    int (*write_x)(void* processor, uint32_t byte_offset, const uint8_t* input, size_t bytes);
} TempAudioGpProvider;

typedef const TempAudioGpProvider* (*TempAudioGpEntry)(void);
