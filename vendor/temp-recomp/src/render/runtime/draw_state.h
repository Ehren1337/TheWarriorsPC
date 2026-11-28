#pragma once
#include <d3d11.h>
#include <stdint.h>
#include "../../../vendor/xboxrecomp-support/src/render/mesh.h"
struct DrawDescription {uint32_t bytes,truncated;};
// Read-only D3D11.0 graphics bindings. Pointers are process-local, not persistent IDs.
DrawDescription describe_draw(ID3D11DeviceContext *context,uint64_t frame,uint64_t draw,
    uint32_t count,int indexed,char *text,uint32_t capacity,const RecompMeshDraw *mesh=nullptr);
