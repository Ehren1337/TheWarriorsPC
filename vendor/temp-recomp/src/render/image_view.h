#pragma once
#include "native_image.h"
#include "image_rows.h"
#include <algorithm>
#include <limits>
namespace temp_recomp {
inline bool PackedImageLevel(const gpu::ImageView& view,uint32_t face,uint32_t level,ImageRows& out){
    const uint64_t faces = (view.description.flags & gpu::ImageCube) ? 6 : 1;
    if (view.reader || !gpu::ValidImageDescription(view) ||
        level >= view.description.levels || face >= faces) return false;
    const auto&d=view.description;const bool block=gpu::ImageCompressed(d.format);
    const uint64_t unit=d.format==gpu::ImageFormat::BC1?8:
        (d.format==gpu::ImageFormat::BC2 || d.format==gpu::ImageFormat::BC3)?16:
        d.format==gpu::ImageFormat::R16Unorm?2:4;
    uint64_t stride=0,chosen_offset=0,chosen_pitch=0,chosen_bytes=0,chosen_rows=0,chosen_slices=0;
    uint64_t trailing_padding = 0;
    for(uint32_t l=0;l<d.levels;++l){
        uint64_t w=std::max(d.width>>l,1u),h=std::max(d.height>>l,1u),z=std::max(d.depth>>l,1u);
        uint64_t bytes=(block?(w+3)/4:w)*unit,rows=block?(h+3)/4:h;
        uint64_t pitch=(bytes+view.row_alignment-1)&~uint64_t(view.row_alignment-1);
        if(pitch>UINT32_MAX || rows*z>SIZE_MAX/pitch || stride>SIZE_MAX-pitch*rows*z)return false;
        if(l==level){chosen_offset=stride;chosen_pitch=pitch;chosen_bytes=bytes;chosen_rows=rows;chosen_slices=z;}
        stride+=pitch*rows*z;
        trailing_padding = pitch - bytes;
    }
    // The final row may omit its padding. Validate every mip and face,
    // including those beyond the requested span, as ValidImage would.
    if (stride > UINT64_MAX / faces || stride * faces - trailing_padding > view.bytes.size())
        return false;
    uint64_t offset=stride*face+chosen_offset;
    uint64_t required=(chosen_rows*chosen_slices-1)*chosen_pitch+chosen_bytes;
    if(offset>view.bytes.size() || required>view.bytes.size()-offset)return false;
    out={{view.bytes.data()+size_t(offset),size_t(required)},uint32_t(chosen_pitch),uint32_t(chosen_bytes),uint32_t(chosen_rows),uint32_t(chosen_slices)};
    return true;
}
} // namespace temp_recomp
