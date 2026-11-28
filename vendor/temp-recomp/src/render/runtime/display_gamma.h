// Portable RGB display ramp. Does not alter source textures or alpha.
#pragma once
#include <stdint.h>
#include <string.h>
typedef struct TempDisplayGamma {uint32_t rgb[256];} TempDisplayGamma;
// Packed entries are 0x00BBGGRR. Reject before touching output. Snapshot permits
// output/input overlap; caller keeps all input bytes stable during this call.
static inline int temp_display_gamma_planar(TempDisplayGamma *out,const uint8_t *red,
    const uint8_t *green,const uint8_t *blue,uint32_t entries) {
    if(!out||!red||!green||!blue||entries!=256)return 0;
    TempDisplayGamma next;
    for(unsigned i=0;i<256;++i)next.rgb[i]=(uint32_t)red[i]|((uint32_t)green[i]<<8)|((uint32_t)blue[i]<<16);
    memcpy(out,&next,sizeof next);return 1;
}
static inline int temp_display_gamma_valid(const TempDisplayGamma *gamma) {
    if(!gamma)return 0;
    for(unsigned i=0;i<256;++i)if(gamma->rgb[i]&0xff000000u)return 0;
    return 1;
}
static inline int temp_display_gamma_identity(const TempDisplayGamma *gamma) {
    if(!gamma)return 0;
    for(unsigned i=0;i<256;++i)if(gamma->rgb[i]!=(i|(i<<8)|(i<<16)))return 0;
    return 1;
}

// Optional process-wide presentation channel for platform adapters. Keeps the
// latest copied ramp before a renderer exists and across renderer recreation.
// Sink runs under channel serialization and must only publish CPU settings;
// never call D3D or reenter this channel from the sink. Borrowed sink/context
// remain alive until a matching disconnect returns. No per-message allocation.
#ifdef __cplusplus
extern "C" {
#endif
typedef int (*TempDisplayGammaSink)(void *,const TempDisplayGamma *);
int temp_display_gamma_publish(const TempDisplayGamma *gamma);
int temp_display_gamma_connect(TempDisplayGammaSink sink,void *context);
int temp_display_gamma_disconnect(TempDisplayGammaSink sink,void *context);
int temp_display_gamma_reset(void); // Only when disconnected.
uint32_t temp_display_gamma_channel_storage_bytes(void);
#ifdef __cplusplus
}
#endif
