#ifndef RECOMP_IMAGE_MORTON_SHADER_H
#define RECOMP_IMAGE_MORTON_SHADER_H
/* Native power-of-two image layout and RGBA byte decoding for compute uploads.
 * Caller validates dimensions/format/span. No guest or device API vocabulary. */
#define RECOMP_IMAGE_MORTON_HLSL \
"uint recomp_morton_index(uint2 p,uint2 size){uint at=0,pos=1;" \
"[loop]for(uint bit=1;bit<size.x||bit<size.y;bit<<=1){" \
"if(bit<size.x){if(p.x&bit)at|=pos;pos<<=1;}" \
"if(bit<size.y){if(p.y&bit)at|=pos;pos<<=1;}}return at;}" \
"uint4 recomp_image_rgba(uint c,uint format){" \
"if(format==2)return uint4(c&255,(c>>8)&255,(c>>16)&255,c>>24);" \
"return uint4((c>>16)&255,(c>>8)&255,c&255,format==1?255:c>>24);}"
#endif
