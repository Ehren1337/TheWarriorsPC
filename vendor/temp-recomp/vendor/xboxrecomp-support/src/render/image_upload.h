#ifndef RECOMP_IMAGE_UPLOAD_H
#define RECOMP_IMAGE_UPLOAD_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Raw borrowed pixels into existing Morton storage. No device/source enums,
 * allocation, color conversion, cache or lifetime ownership. Reject aliases
 * and invalid spans before writing; source pitch may include padding. */
static inline int recomp_image_upload_morton(uint32_t width,uint32_t height,
    uint32_t pixel_bytes,const void *source,size_t source_bytes,size_t pitch,
    void *destination,size_t destination_bytes) {
    if(!width || !height || width>4096 || height>4096 ||
       (width&(width-1)) || (height&(height-1)) ||
       (pixel_bytes!=1 && pixel_bytes!=2 && pixel_bytes!=4) || !source || !destination)return 0;
    size_t row=(size_t)width*pixel_bytes,total=row*height;
    if(pitch<row || (height>1 && pitch>(SIZE_MAX-row)/(height-1)))return 0;
    size_t extent=(height-1)*pitch+row;
    uintptr_t a=(uintptr_t)source,b=(uintptr_t)destination;
    if(source_bytes<extent || destination_bytes<total || a>UINTPTR_MAX-extent ||
       b>UINTPTR_MAX-total || (a<b+total && b<a+extent))return 0;
    uint32_t mx=0,my=0,position=1;
    for(uint32_t bit=1;bit<width || bit<height;bit<<=1){
        if(bit<width){mx|=position;position<<=1;}
        if(bit<height){my|=position;position<<=1;}
    }
    const uint8_t *s=(const uint8_t*)source;uint8_t *d=(uint8_t*)destination;
    if(width==1 || height==1){
        for(uint32_t y=0;y<height;++y)memcpy(d+(size_t)y*row,s+(size_t)y*pitch,row);
        return 1;
    }
    uint32_t ry=0;
    for(uint32_t y=0;y<height;y+=2){
        uint32_t rx=0;const uint8_t *r=s+(size_t)y*pitch;
        for(uint32_t x=0;x<width;x+=2){
            uint8_t *at=d+(size_t)(rx|ry)*pixel_bytes;
            /* Two adjacent pixels from each row form one contiguous 2x2 tile.
             * Constant sizes allow native word/vector copies without alignment. */
            if(pixel_bytes==4){memcpy(at,r+(size_t)x*4,8);memcpy(at+8,r+pitch+(size_t)x*4,8);}
            else if(pixel_bytes==2){memcpy(at,r+(size_t)x*2,4);memcpy(at+4,r+pitch+(size_t)x*2,4);}
            else {memcpy(at,r+x,2);memcpy(at+2,r+pitch+x,2);}
            rx=(rx-(mx&~1u))&mx;
        }
        ry=(ry-(my&~2u))&my;
    }
    return 1;
}
#endif
