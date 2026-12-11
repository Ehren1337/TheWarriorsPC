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
// Carried forward from the project's bundled runtime/gpu/image_record.h.
// Explicit diagnostic/replay ownership for CPU-authoritative native images.
#pragma once
#include "native_image.h"
#include "native_palette.h"
#include "image_view.h"
#include <atomic>
#include <memory>
#include <stdexcept>

namespace temp_recomp {
// GPU-authored targets/feedback must be recorded as target operations. This
// captures CPU image inputs only; a stale target mirror is not a valid source.
// identity must be reserved by the recording session for this CPU resource,
// distinct from live target identities. Advance revision for every replacement
// of that identity, including replacements queued during the same frame.
class ImageRecord final : private gpu::ImageReader {
    friend class DrawRecord;
    friend std::shared_ptr<const ImageRecord> CaptureCpuImage(const gpu::ImageView&, const gpu::PaletteView&,
                                                              uint32_t, uint64_t, size_t);
    // Serialized identity/revision belong to one capture. The renderer also
    // needs a live version token because another capture can reuse both keys
    // and the allocator can recycle this reader's address.
    static uint64_t NextLayoutToken() {
        static std::atomic<uint64_t> previous{0};
        auto value = previous.load(std::memory_order_relaxed);
        do {
            if (value == UINT64_MAX) throw std::overflow_error("Owned image layout token exhausted");
        } while (!previous.compare_exchange_weak(value, value + 1, std::memory_order_relaxed));
        return value + 1;
    }

    gpu::ImageView view_;
    std::vector<uint8_t> bytes_;
    std::weak_ptr<const ImageRecord> allocation_;
    uint64_t signature_=1469598103934665603ull;
    bool HasOwnAllocation(const std::shared_ptr<const ImageRecord>& owner) const noexcept {
        // Callers can also pass an alias into a bundle of images. That
        // control block does not uniquely identify this image allocation.
        return owner.use_count() && !allocation_.owner_before(owner) && !owner.owner_before(allocation_);
    }
    gpu::ImageSignature Signature(const gpu::ImageView&)const override{return {signature_,0};}
    bool Level(const gpu::ImageView&,uint32_t face,uint32_t level,const uint32_t*,bool,
               std::vector<uint8_t>&,ImageRows& rows,bool& borrowed)const override{
        auto packed=view_;packed.reader=nullptr;
        borrowed=true;return PackedImageLevel(packed,face,level,rows);
    }
public:
    static constexpr size_t DefaultLimit=64u*1024*1024;
    ImageRecord(const gpu::ImageView& source,const gpu::PaletteView& palette,
                uint32_t identity,uint64_t revision,size_t limit=DefaultLimit){
        if(!identity||!revision||!gpu::ValidImage(source))
            throw std::invalid_argument("Invalid owned CPU image description or recording identity/revision");
        uint32_t colours[256]{};const uint32_t* colour_data=nullptr;
        if(source.description.flags&gpu::ImagePalette){
            if(source.description.format!=gpu::ImageFormat::Bgra8||!gpu::CopyPalette(palette,colours))
                throw std::invalid_argument("Owned indexed image needs a complete native palette");
            colour_data=colours;
        }
        view_.description=source.description;view_.description.flags&=~gpu::ImagePalette;
        view_.identity=identity;view_.revision=revision;view_.row_alignment=1;
        const auto&d=view_.description;const uint32_t faces=d.flags&gpu::ImageCube?6u:1u;
        uint32_t max_levels=1;for(uint32_t n=std::max({d.width,d.height,d.depth});n>1;n>>=1)++max_levels;
        if(d.levels>max_levels)throw std::invalid_argument("Owned CPU image has excess mip levels");
        const bool block=gpu::ImageCompressed(d.format);
        const size_t unit=d.format==gpu::ImageFormat::BC1?8:
            (d.format==gpu::ImageFormat::BC2||d.format==gpu::ImageFormat::BC3)?16:
            d.format==gpu::ImageFormat::R16Unorm?2:4;
        size_t total=0;
        for(uint32_t f=0;f<faces;++f)for(uint32_t l=0;l<d.levels;++l){
            const size_t w=std::max(d.width>>l,1u),h=std::max(d.height>>l,1u),z=std::max(d.depth>>l,1u);
            const size_t row=(block?(w+3)/4:w)*unit,rows=block?(h+3)/4:h;
            if(row>UINT32_MAX||rows>SIZE_MAX/z||rows*z>SIZE_MAX/row)
                throw std::length_error("Owned CPU image dimensions overflow");
            const size_t bytes=row*rows*z;
            if(bytes>limit||total>limit-bytes)throw std::length_error("Owned CPU image byte limit");
            total+=bytes;
        }
        bytes_.resize(total);std::vector<uint8_t> scratch;size_t offset=0;
        for(uint32_t f=0;f<faces;++f)for(uint32_t l=0;l<d.levels;++l){
            const uint32_t w=std::max(d.width>>l,1u),h=std::max(d.height>>l,1u),z=std::max(d.depth>>l,1u);
            const uint32_t row=uint32_t((block?(w+3)/4:w)*unit),rows=block?(h+3)/4:h;
            ImageRows input;bool borrowed=false;
            const bool valid=source.reader?source.reader->Level(source,f,l,colour_data,true,scratch,input,borrowed):PackedImageLevel(source,f,l,input);
            // A short row leaves undefined upload bytes in the live uploader.
            // Reject it rather than inventing pixels in a replay. Missing whole
            // rows/slices retain CopyImageRows' existing deterministic zero fill.
            if(!valid||(input.rows&&input.slices&&input.row_bytes<row))
                throw std::invalid_argument("Incomplete owned CPU image level");
            const size_t bytes=size_t(row)*rows*z;
            if(!CopyImageRows(std::span<uint8_t>(bytes_).subspan(offset,bytes),row,rows,z,row,input))
                throw std::invalid_argument("Invalid owned CPU image row bounds");
            offset+=bytes;
        }
        for(auto byte:bytes_)signature_=(signature_^byte)*1099511628211ull;
        view_.bytes=bytes_;view_.reader=this;view_.layout_token=NextLayoutToken();
    }
    ImageRecord(const ImageRecord&)=delete;
    ImageRecord&operator=(const ImageRecord&)=delete;
    ImageRecord(ImageRecord&&)=delete;
    ImageRecord&operator=(ImageRecord&&)=delete;
    const gpu::ImageView& View()const noexcept{return view_;}
    size_t Bytes()const noexcept{return bytes_.size();}
};
inline std::shared_ptr<const ImageRecord> CaptureCpuImage(const gpu::ImageView&source,
    const gpu::PaletteView&palette,uint32_t identity,uint64_t revision,size_t limit=ImageRecord::DefaultLimit){
    auto image = std::make_shared<ImageRecord>(source, palette, identity, revision, limit);
    image->allocation_ = image;
    return image;
}
} // namespace temp_recomp
