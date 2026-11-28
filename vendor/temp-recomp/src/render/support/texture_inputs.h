#ifndef RECOMP_TEXTURE_INPUTS_H
#define RECOMP_TEXTURE_INPUTS_H
#include <stdint.h>
/* Native logical stage indices, not source register bits. This fixed four-stage
 * view owns no image, shader, uniform or lifetime. Format validation alone does
 * not prove a material dependency legal: the draw validates earlier-stage,
 * mode, format and filtering requirements for each active dependent sample. */
typedef struct {uint8_t source[4];} RecompTextureInputs;
static inline int recomp_texture_inputs_valid(const RecompTextureInputs *inputs)
{
    if(!inputs)return 0;
    for(unsigned i=0;i<4;++i)if(inputs->source[i]>=4)return 0;
    return 1;
}
#endif
