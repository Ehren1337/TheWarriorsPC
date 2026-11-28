// First binding is the representative of each immutable texture/palette view.
// Choose all representatives before a callback can consume their ownership.
#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <utility>

namespace temp_recomp {
template<class Image,class Palette,class ImageBytes,class PaletteBytes,class Take>
size_t TransferTextureOwnerFootprint(std::array<std::shared_ptr<const Image>,4>& images,
                             std::array<std::shared_ptr<const Palette>,4>& palettes,
                             ImageBytes image_bytes,PaletteBytes palette_bytes,Take&& take) {
    // Compare the original view identities after earlier entries have moved.
    const std::array<const Image*,4> image_ids{images[0].get(),images[1].get(),images[2].get(),images[3].get()};
    const std::array<const Palette*,4> palette_ids{palettes[0].get(),palettes[1].get(),palettes[2].get(),palettes[3].get()};
    size_t total=0;
    auto charge=[&](auto& owner,const auto& ids,size_t stage,auto measure){
        const auto* id=ids[stage];
        if(!id)return;
        for(size_t prior=0;prior<stage;++prior)
            if(ids[prior]==id)return;
        const size_t bytes=measure(*owner);
        total+=bytes;
        static_assert(noexcept(measure(*owner)));
        static_assert(noexcept(take(std::move(owner),bytes)));
        take(std::move(owner),bytes);
    };
    for(size_t stage=0;stage<images.size();++stage){
        charge(images[stage],image_ids,stage,image_bytes);
        charge(palettes[stage],palette_ids,stage,palette_bytes);
    }
    return total;
}
} // namespace temp_recomp
