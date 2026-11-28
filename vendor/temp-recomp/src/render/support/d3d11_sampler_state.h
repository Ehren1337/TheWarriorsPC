#ifndef TEMP_RECOMP_D3D11_SAMPLER_STATE_H
#define TEMP_RECOMP_D3D11_SAMPLER_STATE_H
#include <d3d11.h>
#include "render_state.h"
/* Native API mapping, independent of source GPU enums and image ownership. */
static inline int recomp_d3d11_sampler_state(const RecompSamplerState *s,D3D11_SAMPLER_DESC *out)
{
    if(!out || !recomp_sampler_valid(s))return 0;
    static const D3D11_TEXTURE_ADDRESS_MODE modes[]={D3D11_TEXTURE_ADDRESS_WRAP,D3D11_TEXTURE_ADDRESS_MIRROR,D3D11_TEXTURE_ADDRESS_CLAMP};
    D3D11_SAMPLER_DESC d={0};
    d.Filter=(D3D11_FILTER)((s->min_filter?0x10:0)|(s->mag_filter?4:0)|(s->mip_filter?1:0));
    d.AddressU=modes[s->address_u];d.AddressV=modes[s->address_v];d.AddressW=modes[s->address_w];
    d.MinLOD=s->min_lod;d.MaxLOD=s->max_lod;d.MipLODBias=s->lod_bias;
    *out=d;return 1;
}
#endif
