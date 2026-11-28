#ifndef RECOMP_PALETTE_BINDING_H
#define RECOMP_PALETTE_BINDING_H
#include "image_morton.h"
typedef struct {uint32_t entries,format;} RecompPaletteBinding;
static inline int recomp_palette_valid(const RecompPaletteBinding *s) {
    return s && s->entries && s->entries<=256 && s->format==RECOMP_IMAGE_BGRA8_UNORM;
}
/* Borrowed index storage and BGRA palette, one mip. Structural/capacity/alias
 * failures precede output writes. An out-of-range index fails before palette
 * access; the caller discards any earlier output, as with ordinary decoding. */
static inline int recomp_palette_morton_bgra(const RecompImageDesc *image,const void *indices,size_t bytes,
    const RecompPaletteBinding *palette,const void *colors,size_t color_bytes,uint32_t *out,size_t words) {
    if(!indices || !colors || !out || !recomp_image_morton_valid(image) || image->format!=RECOMP_IMAGE_BGRA8_UNORM ||
       !recomp_palette_valid(palette))return 0;
    size_t count=(size_t)image->width*image->height,extent=count*4,palette_bytes=palette->entries*4;
    uintptr_t input=(uintptr_t)indices,table=(uintptr_t)colors,target=(uintptr_t)out;
    if(bytes<count || color_bytes<palette_bytes || words<count || input>UINTPTR_MAX-count || table>UINTPTR_MAX-palette_bytes ||
       target>UINTPTR_MAX-extent || (input<target+extent && target<input+count) ||
       (table<target+extent && target<table+palette_bytes))return 0;
    uint32_t mx=0,my=0,position=1,row=0;
    for(uint32_t bit=1;bit<image->width || bit<image->height;bit<<=1){
        if(bit<image->width){mx|=position;position<<=1;}if(bit<image->height){my|=position;position<<=1;}}
    const uint8_t *data=(const uint8_t *)indices,*map=(const uint8_t *)colors;
    for(uint32_t y=0;y<image->height;++y){uint32_t column=0;
        for(uint32_t x=0;x<image->width;++x){unsigned index=data[column|row];if(index>=palette->entries)return 0;
            memcpy(out+(size_t)y*image->width+x,map+index*4,4);column=(column-mx)&mx;}
        row=(row-my)&my;}
    return 1;
}
#endif
