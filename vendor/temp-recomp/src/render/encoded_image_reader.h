#pragma once
#include "gpu_image_decode.h"
#include "native_image.h"
namespace temp_recomp {
// Optional separate interface preserves the existing ImageReader vtable. A
// successful call borrows one immutable encoded level through CPU consumption;
// the renderer copies it into its existing fence-owned upload before returning.
class EncodedImageReader {
public:
    virtual ~EncodedImageReader()=default;
    virtual bool EncodedLevel(const gpu::ImageView&,uint32_t face,uint32_t level,
                              const uint32_t*palette,GpuImageInput&)const=0;
};
}
