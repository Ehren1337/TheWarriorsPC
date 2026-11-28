#ifndef RECOMP_D3D11_DEVICE_H
#define RECOMP_D3D11_DEVICE_H
#include <d3d11.h>
/* Extracted from Urbz's device initialization. Identical feature level and
 * driver choice; no second device, context, cache or image allocation. */
static inline HRESULT recomp_d3d11_create_device(IDXGIAdapter *adapter, int warp,
    unsigned flags, ID3D11Device **device, ID3D11DeviceContext **context)
{
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    return D3D11CreateDevice(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN :
        warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, NULL, flags,
        &level, 1, D3D11_SDK_VERSION, device, NULL, context);
}
#endif
