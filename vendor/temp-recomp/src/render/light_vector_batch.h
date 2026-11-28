// Native CPU packing for four point-light vector blocks. No source-console
// addresses, command encoding, renderer state, allocation or ownership changes.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <limits>
#if defined(__SSE2__) && (defined(__clang__) || defined(__GNUC__))
#include <emmintrin.h>
#define TEMP_RECOMP_EXACT_LIGHT_SSE 1
#else
#define TEMP_RECOMP_EXACT_LIGHT_SSE 0
#endif
namespace temp_recomp {
inline constexpr bool kNativeLightVectorBatchAvailable=TEMP_RECOMP_EXACT_LIGHT_SSE;
namespace light_vector_detail {
inline bool Overlap(const void*a,size_t n,const void*b,size_t m){
    const auto x=reinterpret_cast<uintptr_t>(a),y=reinterpret_cast<uintptr_t>(b);
    return x>UINTPTR_MAX-n||y>UINTPTR_MAX-m||x+n>y&&y+m>x;
}
#if TEMP_RECOMP_EXACT_LIGHT_SSE
inline __m128 Bits(uint32_t x,uint32_t y,uint32_t z,uint32_t w){return _mm_castsi128_ps(_mm_set_epi32(int32_t(w),int32_t(z),int32_t(y),int32_t(x)));}
inline __m128 Multiply(__m128 left,__m128 right){
    // Keep source/destination order, including NaN payload selection. Plain C++
    // multiplication permits compiler operand commutation on exceptional values.
    asm volatile("mulps %1,%0":"+x"(left):"x"(right));return left;
}
inline void Store(uint32_t*destination,__m128 value){_mm_storeu_si128(reinterpret_cast<__m128i*>(destination),_mm_castps_si128(value));}
#endif
}
// Each source light has position.xyz,radius,color.rgb,unused (8 raw float words).
// Each result light has three float4 vectors: position/radius squared, color times
// normal factors, and (color times material factors) times scale. The second
// material component preserves the observed material*color operand order.
// Inputs must be valid stable readable spans. Aliasing outputs and unmasked FP
// exceptions reject before output writes. No alternate renderer is invoked.
inline bool BuildLightVectorBatch4(std::span<const uint32_t,32> lights,
    std::span<const uint32_t,3> normal,std::span<const uint32_t,3> material,uint32_t scale,
    std::span<uint32_t,24> first,std::span<uint32_t,24> second){
#if TEMP_RECOMP_EXACT_LIGHT_SSE
    using namespace light_vector_detail;
    if((_mm_getcsr()&0x1f80u)!=0x1f80u)return false;
    for(auto out:{first,second}){
        if(Overlap(out.data(),out.size_bytes(),lights.data(),lights.size_bytes())||
           Overlap(out.data(),out.size_bytes(),normal.data(),normal.size_bytes())||
           Overlap(out.data(),out.size_bytes(),material.data(),material.size_bytes()))return false;
    }
    if(Overlap(first.data(),first.size_bytes(),second.data(),second.size_bytes()))return false;
    const auto radii=Bits(lights[3],lights[11],lights[19],lights[27]);
    std::array<uint32_t,4>squared;Store(squared.data(),Multiply(radii,radii));
    const auto normal_vector=Bits(normal[0],normal[1],normal[2],0);
    const auto scale_vector=Bits(scale,scale,scale,0);
    for(unsigned i=0;i<4;++i){
        const auto*input=lights.data()+i*8;auto*output=(i<2?first.data():second.data())+(i&1)*12;
        Store(output,Bits(input[0],input[1],input[2],squared[i]));
        Store(output+4,Multiply(Bits(input[4],input[5],input[6],0),normal_vector));
        const auto left=Bits(input[4],material[1],input[6],0);
        const auto right=Bits(material[0],input[5],material[2],0);
        Store(output+8,Multiply(Multiply(left,right),scale_vector));
    }
    return true;
#else
    (void)lights;(void)normal;(void)material;(void)scale;(void)first;(void)second;
    return false;
#endif
}
} // namespace temp_recomp
#undef TEMP_RECOMP_EXACT_LIGHT_SSE
