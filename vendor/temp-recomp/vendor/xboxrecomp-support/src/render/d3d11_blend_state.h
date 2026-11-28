#ifndef TEMP_RECOMP_D3D11_BLEND_STATE_H
#define TEMP_RECOMP_D3D11_BLEND_STATE_H
#include <d3d11.h>
#include "render_state.h"
/* Native API mapping; no source GPU values. Caller binds constant separately. */
static inline int recomp_d3d11_blend_state(const RecompBlendState *s,D3D11_BLEND_DESC *out)
{
    if(!out || !recomp_blend_valid(s))return 0;
    static const D3D11_BLEND factors[]={D3D11_BLEND_ZERO,D3D11_BLEND_ONE,
        D3D11_BLEND_SRC_COLOR,D3D11_BLEND_INV_SRC_COLOR,D3D11_BLEND_SRC_ALPHA,
        D3D11_BLEND_INV_SRC_ALPHA,D3D11_BLEND_DEST_ALPHA,D3D11_BLEND_INV_DEST_ALPHA,
        D3D11_BLEND_DEST_COLOR,D3D11_BLEND_INV_DEST_COLOR,D3D11_BLEND_SRC_ALPHA_SAT,
        D3D11_BLEND_BLEND_FACTOR,D3D11_BLEND_INV_BLEND_FACTOR};
    static const D3D11_BLEND_OP ops[]={D3D11_BLEND_OP_ADD,D3D11_BLEND_OP_SUBTRACT,
        D3D11_BLEND_OP_REV_SUBTRACT,D3D11_BLEND_OP_MIN,D3D11_BLEND_OP_MAX};
    D3D11_BLEND_DESC d={0};D3D11_RENDER_TARGET_BLEND_DESC *r=&d.RenderTarget[0];
    r->BlendEnable=s->enabled;r->SrcBlend=factors[s->src_color];r->DestBlend=factors[s->dst_color];
    r->SrcBlendAlpha=factors[s->src_alpha];r->DestBlendAlpha=factors[s->dst_alpha];
    r->BlendOp=ops[s->color_op];r->BlendOpAlpha=ops[s->alpha_op];r->RenderTargetWriteMask=(UINT8)s->write_mask;
    *out=d;return 1;
}
#endif
