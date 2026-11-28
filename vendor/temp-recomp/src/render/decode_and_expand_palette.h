#pragma once
#include "gpu_image_decode.h"

namespace temp_recomp {
inline constexpr uint32_t ExpandIndexedPalette = 11;
static_assert(ExpandIndexedPalette == uint32_t(GpuImageEncoding::Palette8) + 1);

inline std::string_view DecodeAndExpandPaletteShader(const char* policy) {
    constexpr std::string_view decl = "ByteAddressBuffer palette_image:register(t1);";
    constexpr std::string_view entry = "[numthreads(8,8,1)]void main(uint3 thread:SV_DispatchThreadID){";
    constexpr auto decl_at = GpuImageDecodeHlsl.find(decl);
    constexpr auto entry_at = GpuImageDecodeHlsl.find(entry);
    static_assert(decl_at < entry_at && entry_at != std::string_view::npos);
    constexpr auto decl_end = decl_at + decl.size();
    constexpr auto entry_end = entry_at + entry.size();

    static const std::string source = [] {
        std::string text(GpuImageDecodeHlsl);
        // Insert the later block first to preserve the known offsets.
        text.insert(entry_end, R"hlsl(
 [branch] if (encoding == 11u) {
  if (thread.x >= width || thread.y >= height) return;
  uint4 original = compact_palette_image.Load(int3(thread.xy, 0));
  store_decoded(thread.xy, uint4(
   palette_channel(original, pitch & 7u),
   palette_channel(original, (pitch >> 3u) & 7u),
   palette_channel(original, (pitch >> 6u) & 7u),
   palette_channel(original, (pitch >> 9u) & 7u)));
  return;
 }
)hlsl");
        text.insert(decl_end, R"hlsl(
Texture2D<uint4> compact_palette_image:register(t2);
uint palette_channel(uint4 v, uint code) {
 return code == 4u ? 0u : code == 5u ? 255u : v[code];
}
)hlsl");
        return text;
    }();
    if (GpuImageDecodeShader(policy) == GpuImageDecodeHlsl) return source;
    static const std::string reference = "#define TEMP_RECOMP_GPU_MORTON_REFERENCE\n" + source;
    return reference;
}
} // namespace temp_recomp
