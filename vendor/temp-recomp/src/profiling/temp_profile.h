// Shared runtime profiling status. No game addresses or renderer dependency.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// Broad diagnostic scopes are enabled only by TEMP_RECOMP_PROFILE_BROAD=1.
// End on the same thread, once, in stack order. No ownership of guest state.
typedef struct { uint32_t id; int32_t active; uint64_t connection; } TempProfileZone;
enum TempProfileScope {
    TEMP_PROFILE_GAME_MODULE, TEMP_PROFILE_GAME_WORLD, TEMP_PROFILE_PRODUCER_WAIT,
    TEMP_PROFILE_PACKET_EXEC, TEMP_PROFILE_TEXTURE_PREPARE, TEMP_PROFILE_VERTEX_PACK,
    TEMP_PROFILE_CPU_RASTER, TEMP_PROFILE_PRESENT, TEMP_PROFILE_AUDIO_VOICE,
    TEMP_PROFILE_AUDIO_DSP, TEMP_PROFILE_KERNEL_WAIT, TEMP_PROFILE_KERNEL_IO,
    TEMP_PROFILE_KERNEL_OTHER
};
int temp_profile_broad_enabled(void);
TempProfileZone temp_profile_begin(enum TempProfileScope scope);
void temp_profile_end(TempProfileZone zone);
// Whether this build includes the Tracy client; recording is on-demand.
int temp_profile_available(void);
// Current connection state. This does not start a recording or connect a viewer.
int temp_profile_connected(void);
#ifdef __cplusplus
}
#endif
