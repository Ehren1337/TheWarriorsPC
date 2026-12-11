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
// Carried forward from the projectâ€™s bundled runtime/gpu/image.h.
#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <memory>
#include <string>
#include <vector>
#include "native_palette.h"
#include "native_image_format.h"
namespace temp_recomp {struct ImageRows;}
namespace gpu {
struct ImageView;
// complete_content covers every encoded byte of an immutable view. Only those
// readers may reuse an upload across different snapshot revision numbers.
// Sampled/mutable readers and reader-less clients retain revision invalidation.
struct ImageSignature {uint64_t value=0,hashed_bytes=0;bool complete_content=false;};
// Immutable native resource version. Upload publication records queue order;
// it does not claim GPU completion. CPU decoding is an explicit native readback.
class ImageResource {
public:
    virtual ~ImageResource()=default;
    virtual ImageSignature Signature()const noexcept=0;
    virtual bool Level(uint32_t face,uint32_t level,std::vector<uint8_t>&scratch,
                       temp_recomp::ImageRows&rows,bool&borrowed)const=0;
};
// Diagnostic roles can overlap when one immutable snapshot has multiple uses.
enum class ImageBindingUse:uint8_t { Texture=1,Target=2,TargetUpload=4 };
// Explicit opt-in for a reader whose signature depends only on the exact
// direct guest span and the existing renderer DirtyEpoch(image.identity).
struct DirectGuestImageSignature {};

class ImageReader {
public:
    virtual ~ImageReader()=default;
    virtual ImageSignature Signature(const ImageView&)const=0;
    virtual bool Level(const ImageView&,uint32_t face,uint32_t level,const uint32_t* palette,
                       bool direct,std::vector<uint8_t>& scratch,temp_recomp::ImageRows& rows,
                       bool& borrowed)const=0;
    virtual std::string Debug(const ImageView&,bool& zero)const {zero=false;return "native image";}
    virtual uintptr_t LayoutIdentity()const noexcept{return reinterpret_cast<uintptr_t>(this);}
    virtual bool WantsResource()const noexcept{return false;}
    // Indexed GPU versions are qualified only for this exact immutable palette.
    virtual std::shared_ptr<const PaletteVersion>ResourcePalette()const{return{};}
    virtual std::shared_ptr<const ImageResource> Resource()const{return{};}
    virtual void PublishResource(std::shared_ptr<const ImageResource>)const{}
    // Metadata observation only;must not read source pixels or change rendering.
    virtual void ObserveBinding(ImageBindingUse)const noexcept{}

    // Optional view for readers that permanently own both versions. Valid
    // for the current CPU bind while the caller keeps this reader alive.
    // Never retain these pointers for queued GPU work.
    struct BorrowedBinding {
        const ImageResource* resource = nullptr;
        const PaletteVersion* palette = nullptr;
    };
    virtual BorrowedBinding BorrowResourceBinding() const noexcept { return {}; }
};
// identity names an image, not a guest address. Native applications use packed
// mip/face data with reader=null and advance revision when its bytes change.
// Keep bytes and any reader alive until CPU consumption (Fence/WaitFence).
// Reader/layout_token support asset loaders without exposing their encoding to
// the graphics device. Native packed data uses row_alignment (power of two).
struct ImageView {
    ImageDescription description;
    uint32_t identity=0,resource=0,row_alignment=1;
    std::span<const uint8_t> bytes;
    uint64_t revision=0,layout_token=0;
    const ImageReader* reader=nullptr;
};
inline bool ImageBound(const ImageView& v){return v.reader || v.bytes.data();}
inline bool ImageCompressed(ImageFormat f){return f==ImageFormat::BC1 || f==ImageFormat::BC2 || f==ImageFormat::BC3;}
inline bool ValidImageDescription(const ImageView& v){
    const auto&d=v.description;
    return ImageBound(v) && d.width && d.height && d.depth && d.levels && d.levels<=15 &&
        d.width<=32768 && d.height<=32768 && d.depth<=2048 &&
        d.format<ImageFormat::Unknown && !(d.flags&~uint8_t(15)) && d.shadow<=kF24ShadowDepth &&
        (d.shadow!=kF24ShadowDepth || (d.format==ImageFormat::R32Float && d.depth==1 && !(d.flags&(ImageCube|ImagePalette)))) &&
        (!(d.flags&ImageCube)||(d.depth==1 && d.width==d.height)) &&
        (v.reader || (!(d.flags&ImagePalette) && v.row_alignment &&
            v.row_alignment<=65536 && !(v.row_alignment&(v.row_alignment-1))));
}
inline bool PackedImageFits(const ImageView& v) {
    if(v.reader)return true;
    const auto&d=v.description;const bool compressed=ImageCompressed(d.format);
    const uint64_t unit=d.format==ImageFormat::BC1?8:(d.format==ImageFormat::BC2||d.format==ImageFormat::BC3)?16:d.format==ImageFormat::R16Unorm?2:4;
    uint64_t face=0,last_pitch=0,last_bytes=0;
    for(uint32_t l=0;l<d.levels;++l){
        const uint64_t w=std::max(d.width>>l,1u),h=std::max(d.height>>l,1u),z=std::max(d.depth>>l,1u);
        const uint64_t bytes=(compressed?(w+3)/4:w)*unit,rows=compressed?(h+3)/4:h;
        const uint64_t pitch=(bytes+v.row_alignment-1)&~uint64_t(v.row_alignment-1);
        if(pitch>UINT32_MAX || rows*z>UINT64_MAX/pitch || face>UINT64_MAX-pitch*rows*z)return false;
        face+=pitch*rows*z;last_pitch=pitch;last_bytes=bytes;
    }
    const uint64_t faces=d.flags&ImageCube?6:1;
    if(face>UINT64_MAX/faces)return false;
    return face*faces-last_pitch+last_bytes<=v.bytes.size();
}
inline bool ValidImage(const ImageView&v){return ValidImageDescription(v)&&PackedImageFits(v);}

// Optional source recorder adapter. Native applications do not need one.
class ImageSource:public ImageReader {
public:
    virtual ImageView Capture(uint32_t resource)=0;
};
} // namespace gpu
