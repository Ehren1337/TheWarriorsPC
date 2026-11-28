#ifndef TEMP_RECOMP_D3D11_DEPTH_STATE_H
#define TEMP_RECOMP_D3D11_DEPTH_STATE_H
#include <d3d11.h>
#include "render_state.h"
/* Native API mapping only: source GPU encodings stay in source adapters. */
static inline int recomp_d3d11_depth_state(const RecompDepthStencilState *s,D3D11_DEPTH_STENCIL_DESC *out)
{
    if(!out || !recomp_depth_stencil_valid(s))return 0;
    static const D3D11_STENCIL_OP ops[]={D3D11_STENCIL_OP_KEEP,D3D11_STENCIL_OP_ZERO,
        D3D11_STENCIL_OP_REPLACE,D3D11_STENCIL_OP_INCR_SAT,D3D11_STENCIL_OP_DECR_SAT,
        D3D11_STENCIL_OP_INVERT,D3D11_STENCIL_OP_INCR,D3D11_STENCIL_OP_DECR};
    D3D11_DEPTH_STENCIL_DESC d={0};
    d.DepthEnable=s->depth_enabled;d.DepthWriteMask=s->depth_write?D3D11_DEPTH_WRITE_MASK_ALL:D3D11_DEPTH_WRITE_MASK_ZERO;
    d.DepthFunc=s->depth_enabled?(D3D11_COMPARISON_FUNC)(s->depth_compare+1):D3D11_COMPARISON_ALWAYS;
    d.StencilEnable=s->stencil_enabled;d.StencilReadMask=(UINT8)s->stencil_read_mask;d.StencilWriteMask=(UINT8)s->stencil_write_mask;
    d.FrontFace.StencilFunc=s->stencil_enabled?(D3D11_COMPARISON_FUNC)(s->stencil_compare+1):D3D11_COMPARISON_ALWAYS;
    d.FrontFace.StencilFailOp=s->stencil_enabled?ops[s->stencil_fail]:D3D11_STENCIL_OP_KEEP;
    d.FrontFace.StencilDepthFailOp=s->stencil_enabled?ops[s->stencil_depth_fail]:D3D11_STENCIL_OP_KEEP;
    d.FrontFace.StencilPassOp=s->stencil_enabled?ops[s->stencil_pass]:D3D11_STENCIL_OP_KEEP;
    d.BackFace=d.FrontFace;*out=d;return 1;
}
#endif
