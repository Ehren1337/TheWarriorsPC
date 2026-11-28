#ifndef RECOMP_COLOR_UNIFORM_H
#define RECOMP_COLOR_UNIFORM_H
#include <stdint.h>
/* Native normalized color, independent of source registers, formats or objects.
 * rgba8 has red in bits 0..7, green 8..15, blue 16..23 and alpha 24..31. */
typedef struct {float rgba[4];} RecompColorUniform;
static inline int recomp_color_uniform_write(RecompColorUniform *out,uint32_t rgba8) {
    if(!out)return 0;
    for(unsigned i=0;i<4;++i)out->rgba[i]=((rgba8>>(i*8))&255)/255.0f;
    return 1;
}
static inline int recomp_color_uniform_valid(const RecompColorUniform *color) {
    if(!color)return 0;
    for(unsigned i=0;i<4;++i)if(!(color->rgba[i]>=0 && color->rgba[i]<=1))return 0;
    return 1;
}
#endif
