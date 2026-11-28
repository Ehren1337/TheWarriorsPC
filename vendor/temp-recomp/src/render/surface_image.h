#pragma once
#include "native_image.h"
#include "image_rows.h"
#include "surface_rows.h"
namespace temp_recomp {
// Stack-owned bridge for an immediate surface upload. No allocation or copied
// payload. Unlike packed mip views, mirror rows may have any valid pitch.
class SurfaceRowsImage final:public gpu::ImageReader {
    SurfaceMemoryView memory_;
public:
    explicit SurfaceRowsImage(SurfaceMemoryView memory):memory_(memory){}
    gpu::ImageView View(uint32_t identity,uint32_t width,uint32_t height,uint64_t revision)const{
        gpu::ImageView view;view.description={width,height,1,1,gpu::ImageFormat::Bgra8,0,0,0};
        view.identity=identity;view.bytes=memory_.bytes;view.revision=revision;view.reader=this;return view;
    }
    gpu::ImageSignature Signature(const gpu::ImageView&view)const override{return {view.revision,0};}
    bool Level(const gpu::ImageView&view,uint32_t face,uint32_t level,const uint32_t*,bool,
               std::vector<uint8_t>&,ImageRows&rows,bool&borrowed)const override{
        const auto&d=view.description;
        if(face||level||d.depth!=1||d.levels!=1||d.format!=gpu::ImageFormat::Bgra8||d.flags||d.shadow||
           !ValidSurfaceRows(memory_,d.width,d.height))return false;
        const size_t extent=size_t(d.height-1)*memory_.pitch+size_t(d.width)*4;
        rows={memory_.bytes.first(extent),memory_.pitch,d.width*4,d.height,1};borrowed=true;return true;
    }
};
} // namespace temp_recomp
