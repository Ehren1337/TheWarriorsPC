#include "temp_profile.h"
#include <cstdlib>
#include <cstring>
#ifdef NATIVE_RECOMP_TRACY
#include <tracy/Tracy.hpp>
#include <tracy/TracyC.h>
#endif
extern "C" int temp_profile_available(void) {
#ifdef NATIVE_RECOMP_TRACY
    return 1;
#else
    return 0;
#endif
}
extern "C" int temp_profile_connected(void) {
#ifdef NATIVE_RECOMP_TRACY
    return TracyIsConnected ? 1 : 0;
#else
    return 0;
#endif
}

extern "C" int temp_profile_broad_enabled(void) {
#ifdef NATIVE_RECOMP_TRACY
    static const bool enabled=[] { const char *v=std::getenv("TEMP_RECOMP_PROFILE_BROAD"); return v && std::strcmp(v,"1")==0; }();
    return enabled?1:0;
#else
    return 0;
#endif
}
extern "C" TempProfileZone temp_profile_begin(enum TempProfileScope scope) {
#ifdef NATIVE_RECOMP_TRACY
    if(!temp_profile_broad_enabled() || !TracyIsConnected)return {};
#define PROFILE_CASE(kind,label) case kind: { TracyCZoneN(z,label,1); return {z.id,z.active,z.connectionId}; }
    switch(scope) {
    PROFILE_CASE(TEMP_PROFILE_GAME_MODULE,"Game module update (elapsed)")
    PROFILE_CASE(TEMP_PROFILE_GAME_WORLD,"Game world update (elapsed)")
    PROFILE_CASE(TEMP_PROFILE_PRODUCER_WAIT,"Game worker: renderer acknowledgment wait")
    PROFILE_CASE(TEMP_PROFILE_PACKET_EXEC,"Command stream scan / execution")
    PROFILE_CASE(TEMP_PROFILE_TEXTURE_PREPARE,"Adapter texture preparation / hash")
    PROFILE_CASE(TEMP_PROFILE_VERTEX_PACK,"Adapter vertex gathering / packing")
    PROFILE_CASE(TEMP_PROFILE_CPU_RASTER,"Adapter batch execution (includes fallback)")
    PROFILE_CASE(TEMP_PROFILE_PRESENT,"Display conversion / window update")
    PROFILE_CASE(TEMP_PROFILE_AUDIO_VOICE,"Audio voice processing")
    PROFILE_CASE(TEMP_PROFILE_AUDIO_DSP,"Audio DSP processing")
    PROFILE_CASE(TEMP_PROFILE_KERNEL_WAIT,"Guest kernel wait / lock API")
    PROFILE_CASE(TEMP_PROFILE_KERNEL_IO,"Guest file I/O API")
    PROFILE_CASE(TEMP_PROFILE_KERNEL_OTHER,"Guest kernel dispatch")
    default:return {};
    }
#undef PROFILE_CASE
#else
    (void)scope;return {};
#endif
}
extern "C" void temp_profile_end(TempProfileZone zone) {
#ifdef NATIVE_RECOMP_TRACY
    TracyCZoneCtx z={zone.id,zone.active,zone.connection};
    TracyCZoneEnd(z);
#else
    (void)zone;
#endif
}
