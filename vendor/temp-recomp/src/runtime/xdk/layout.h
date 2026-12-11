/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Moved from the project's bundled XboxXBERecomp runtime/xdk/layout.h.
#pragma once
// XDK data layouts come from the image config (sdk/xdk/<build>/layout.toml), data addresses from its [data]. One the
// config lacks is unknown and traps where it is first needed rather than being guessed.
#include <cstdint>
#include <cstdlib>
#include <iterator>

#include "../core/log.h"
#include "image_symbols.h"

namespace xdk {
constexpr uint32_t kUnknown = 0xFFFFFFFFu;
struct LayoutKey {
    const char* name;
    uint32_t value;
};
template <size_t N>
constexpr bool AllKnown(const LayoutKey (&keys)[N]) {
    for (auto& k : keys)
        if (k.value == kUnknown) return false;
    return true;
}
[[noreturn]] inline void LayoutMissing(const char* lib, const LayoutKey* keys, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (keys[i].value == kUnknown) LOGE("%s: %s is unknown for this image, add it to the config", lib, keys[i].name);
    logx::Flush();
    std::abort();
}
}  // namespace xdk

#define XDK_KEY(name) ::xdk::LayoutKey{#name, XDK_##name}
#define XDK_DATA(name) ::xdk::LayoutKey{#name, HAS_##name ? SYM(name) : ::xdk::kUnknown}
#define XDK_REQUIRE(lib, ...)                                                                  \
    do {                                                                                       \
        static constexpr ::xdk::LayoutKey keys_[] = {__VA_ARGS__};                             \
        if constexpr (!::xdk::AllKnown(keys_)) ::xdk::LayoutMissing(lib, keys_, std::size(keys_)); \
    } while (0)

#ifndef XDK_CDevice_Push
#define XDK_CDevice_Push 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_PushThreshold
#define XDK_CDevice_PushThreshold 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_BaseVertex
#define XDK_CDevice_BaseVertex 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_IndexBuffer
#define XDK_CDevice_IndexBuffer 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_ZScale
#define XDK_CDevice_ZScale 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_SuperSampleX
#define XDK_CDevice_SuperSampleX 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_SuperSampleY
#define XDK_CDevice_SuperSampleY 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Transforms
#define XDK_CDevice_Transforms 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Textures
#define XDK_CDevice_Textures 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Palettes
#define XDK_CDevice_Palettes 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_RenderTarget
#define XDK_CDevice_RenderTarget 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Depth
#define XDK_CDevice_Depth 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_BackBuffer
#define XDK_CDevice_BackBuffer 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_FrontBuffer
#define XDK_CDevice_FrontBuffer 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_SwapCount
#define XDK_CDevice_SwapCount 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Size
#define XDK_CDevice_Size 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Flags
#define XDK_CDevice_Flags 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Time
#define XDK_CDevice_Time 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_PixelShader
#define XDK_CDevice_PixelShader 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VertexShader
#define XDK_CDevice_VertexShader 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_BackBufferScale
#define XDK_CDevice_BackBufferScale 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Viewport
#define XDK_CDevice_Viewport 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_ScreenSpaceOffset
#define XDK_CDevice_ScreenSpaceOffset 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_AutoDepth
#define XDK_CDevice_AutoDepth 0xFFFFFFFFu
#endif
#ifndef XDK_VBlank_RecordVersion
#define XDK_VBlank_RecordVersion 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VBlankCallback
#define XDK_CDevice_VBlankCallback 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VBlankEvent
#define XDK_CDevice_VBlankEvent 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_DisplayFlags
#define XDK_CDevice_DisplayFlags 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VBlankCount
#define XDK_CDevice_VBlankCount 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_Field
#define XDK_CDevice_Field 0xFFFFFFFFu
#endif
#ifndef XDK_Gamma_RecordVersion
#define XDK_Gamma_RecordVersion 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_GammaCurrent
#define XDK_CDevice_GammaCurrent 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_GammaRamps
#define XDK_CDevice_GammaRamps 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_GammaPending
#define XDK_CDevice_GammaPending 0xFFFFFFFFu
#endif
#ifndef XDK_PixelShader_Definition
#define XDK_PixelShader_Definition 0xFFFFFFFFu
#endif
#ifndef XDK_DirtyFlags_Texture
#define XDK_DirtyFlags_Texture 0xFFFFFFFFu
#endif
#ifndef XDK_TextureState_Stage
#define XDK_TextureState_Stage 0xFFFFFFFFu
#endif
#ifndef XDK_Stream_Size
#define XDK_Stream_Size 0xFFFFFFFFu
#endif
#ifndef XDK_Stream_Stride
#define XDK_Stream_Stride 0xFFFFFFFFu
#endif
#ifndef XDK_Stream_Buffer
#define XDK_Stream_Buffer 0xFFFFFFFFu
#endif
#ifndef XDK_CDirectSoundStream_Vtable
#define XDK_CDirectSoundStream_Vtable 0xFFFFFFFFu
#endif
#ifndef XDK_CDirectSoundStream_Vtable2
#define XDK_CDirectSoundStream_Vtable2 0xFFFFFFFFu
#endif
#ifndef XDK_EffectsImage_Skip0
#define XDK_EffectsImage_Skip0 0xFFFFFFFFu
#endif
#ifndef XDK_EffectsImage_Skip1
#define XDK_EffectsImage_Skip1 0xFFFFFFFFu
#endif
#ifndef XDK_EffectsImage_Desc
#define XDK_EffectsImage_Desc 0xFFFFFFFFu
#endif
#ifndef XDK_XPP_Current
#define XDK_XPP_Current 0xFFFFFFFFu
#endif
#ifndef XDK_XPP_Changed
#define XDK_XPP_Changed 0xFFFFFFFFu
#endif
#ifndef XDK_XPP_Previous
#define XDK_XPP_Previous 0xFFFFFFFFu
#endif

#ifndef XDK_CDevice_VertexShaderHandle
#define XDK_CDevice_VertexShaderHandle 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VertexProgramStart
#define XDK_CDevice_VertexProgramStart 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VertexProgram
#define XDK_CDevice_VertexProgram 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VertexInputHandle
#define XDK_CDevice_VertexInputHandle 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VertexInputCount
#define XDK_CDevice_VertexInputCount 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_VertexInputs
#define XDK_CDevice_VertexInputs 0xFFFFFFFFu
#endif
#ifndef XDK_VertexProgram_Slots
#define XDK_VertexProgram_Slots 0xFFFFFFFFu
#endif
// The build whose original library keeps its own device record while the runtime reads it, where the ordinary
// tables of that build replace the library instead (D3D8LTCG).
#ifndef XDK_Device_SourceRecord
#define XDK_Device_SourceRecord 0xFFFFFFFFu
#endif
// The words D3D_SetFence writes: 8 on 5849, 6 on older builds and on 5455.
#ifndef XDK_SourceFence_PacketWords
#define XDK_SourceFence_PacketWords 0xFFFFFFFFu
#endif
// The bits the library's device init ors into D3D__DirtyFlags: 0xFF7F7F on 5849 and 5455, 0x7F7F on 5233.
#ifndef XDK_DirtyFlags_DeviceInit
#define XDK_DirtyFlags_DeviceInit 0xFFFFFFFFu
#endif
// The vertex shader the library's device init selects before FVF 2, so that the execution mode is sent: 4 on 5849,
// 5455 and 5233 (unknown here); 0 where the init selects only FVF 2 (4928).
#ifndef XDK_DeviceInit_ExecutionModeShader
#define XDK_DeviceInit_ExecutionModeShader 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_RegisterBase
#define XDK_CDevice_RegisterBase 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_MultiSampleType
#define XDK_CDevice_MultiSampleType 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_BufferCount
#define XDK_CDevice_BufferCount 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_FenceReport
#define XDK_CDevice_FenceReport 0xFFFFFFFFu
#endif
#ifndef XDK_VertexShader_RecordVersion
#define XDK_VertexShader_RecordVersion 0xFFFFFFFFu
#endif

#ifndef XDK_CDevice_DepthPitch
#define XDK_CDevice_DepthPitch 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_FvfDepthLimit
#define XDK_CDevice_FvfDepthLimit 0xFFFFFFFFu
#endif

// Native projection/viewport CPU interoperability fields. Unknown layouts reject.
#ifndef XDK_CDevice_ProjectionNear
#define XDK_CDevice_ProjectionNear 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_ProjectionFar
#define XDK_CDevice_ProjectionFar 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_AdjustedProjection
#define XDK_CDevice_AdjustedProjection 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_RenderWidth
#define XDK_CDevice_RenderWidth 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_RenderHeight
#define XDK_CDevice_RenderHeight 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_ScissorCount
#define XDK_CDevice_ScissorCount 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_ScissorExclusive
#define XDK_CDevice_ScissorExclusive 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_DepthBoundsFixed
#define XDK_CDevice_DepthBoundsFixed 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_DepthBoundsProgram
#define XDK_CDevice_DepthBoundsProgram 0xFFFFFFFFu
#endif
#ifndef XDK_CDevice_DepthBoundsControl
#define XDK_CDevice_DepthBoundsControl 0xFFFFFFFFu
#endif
#ifndef XDK_DirtyFlags_TransformView
#define XDK_DirtyFlags_TransformView 0xFFFFFFFFu
#endif
#ifndef XDK_DirtyFlags_TransformProjection
#define XDK_DirtyFlags_TransformProjection 0xFFFFFFFFu
#endif
#ifndef XDK_DirtyFlags_TransformTexture
#define XDK_DirtyFlags_TransformTexture 0xFFFFFFFFu
#endif
#ifndef XDK_DirtyFlags_TransformWorld
#define XDK_DirtyFlags_TransformWorld 0xFFFFFFFFu
#endif

#ifndef XDK_CDevice_Scissors
#define XDK_CDevice_Scissors 0xFFFFFFFFu
#endif

#ifndef XDK_Tile_RecordVersion
#define XDK_Tile_RecordVersion 0xFFFFFFFFu
#endif

#ifndef XDK_CDevice_Tiles
#define XDK_CDevice_Tiles 0xFFFFFFFFu
#endif

#ifndef XDK_CDevice_TileController
#define XDK_CDevice_TileController 0xFFFFFFFFu
#endif

#ifndef XDK_Tile_Count
#define XDK_Tile_Count 0xFFFFFFFFu
#endif

#ifndef XDK_Tile_Size
#define XDK_Tile_Size 0xFFFFFFFFu
#endif
