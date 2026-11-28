// Independent encoded-image decode candidate. No Xbox addresses or device state.
#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <stdexcept>

namespace temp_recomp {
inline bool GpuImageDecodeEnabled(const char*value){
    if(!value||std::string_view(value)=="1")return true;
    if(std::string_view(value)=="0")return false;
    throw std::invalid_argument("TEMP_RECOMP_GPU_IMAGE_DECODE must be0or1");
}
enum class GpuImageEncoding : uint32_t {
    Bgra8, Bgrx8, Bgr565, Bgra1555, Bgrx1555, Bgra4444,
    L8, Al8, A8, La8, Palette8,
};
struct GpuImageInput {
    std::span<const uint8_t> bytes;
    std::span<const uint32_t> palette;
    GpuImageEncoding encoding{};
    uint32_t width=0,height=0,pitch=0;
    bool morton=false;
};
struct GpuImageDecodePlan {
    // Exactly the root constants consumed by the compute shader.
    std::array<uint32_t,8> constants{};
    uint32_t source_bytes=0,upload_bytes=0;
    uint32_t AlignedSourceBytes() const { return (source_bytes + 3u) & ~3u; }
    std::array<uint32_t,2> Workgroups() const noexcept {
        const uint32_t span = constants[6] ? 16u : 8u;
        return {(constants[0] + span - 1) / span, (constants[1] + span - 1) / span};
    }
};
inline uint32_t GpuImageUnit(GpuImageEncoding encoding) {
    switch(encoding) {
    case GpuImageEncoding::Bgra8:case GpuImageEncoding::Bgrx8:return 4;
    case GpuImageEncoding::Bgr565:case GpuImageEncoding::Bgra1555:
    case GpuImageEncoding::Bgrx1555:case GpuImageEncoding::Bgra4444:
    case GpuImageEncoding::La8:return 2;
    case GpuImageEncoding::L8:case GpuImageEncoding::Al8:
    case GpuImageEncoding::A8:case GpuImageEncoding::Palette8:return 1;
    default:return 0;
    }
}
inline std::optional<GpuImageDecodePlan> PlanGpuImageDecode(const GpuImageInput&input) {
    const auto unit=GpuImageUnit(input.encoding);
    if(!unit||!input.width||!input.height||input.width>16384||input.height>16384||
       input.bytes.empty()||(input.encoding==GpuImageEncoding::Palette8&&input.palette.size()!=256))return {};
    const uint64_t row=uint64_t(input.width)*unit;
    uint64_t required=0;uint32_t mx=0,my=0;
    if(input.morton) {
        if(!std::has_single_bit(input.width)||!std::has_single_bit(input.height))return {};
        const unsigned x_bits = std::countr_zero(input.width);
        const unsigned y_bits = std::countr_zero(input.height);
        const unsigned paired_bits = 2u * (x_bits < y_bits ? x_bits : y_bits);
        const uint32_t paired = (uint32_t(1) << paired_bits) - 1;
        const uint32_t tail = ((uint32_t(1) << (x_bits + y_bits)) - 1) ^ paired;
        mx = paired & 0x55555555u;
        my = paired & 0xaaaaaaaau;
        if (x_bits > y_bits) mx |= tail;
        else my |= tail;
        required=row*input.height;
    }else {
        if(input.pitch<row)return {};
        required=uint64_t(input.height-1)*input.pitch+row;
    }
    if(required>input.bytes.size()||required>UINT32_MAX-1027u)return {};
    const uint32_t aligned=(uint32_t(required)+3u)&~3u;
    const bool palette=input.encoding==GpuImageEncoding::Palette8;
    GpuImageDecodePlan plan;
    // Both dimensions are validated powers of two in Morton mode. With a
    // low bit on each axis, every aligned 2x2 block occupies one source word.
    const bool palette_quads = palette && input.morton && input.width >= 2 && input.height >= 2;
    plan.constants={input.width,input.height,uint32_t(input.encoding),input.pitch,mx,my,
                    uint32_t(palette_quads),uint32_t(input.morton)};
    plan.source_bytes=uint32_t(required);plan.upload_bytes=aligned+(palette?1024u:0u);
    return plan;
}
// A validated plan can upload only its encoded rows when an immutable palette
// already belongs to this submission. Raw-word padding is private to the upload.
inline bool CopyGpuImageDecodeInput(const GpuImageInput& input, const GpuImageDecodePlan& plan,
                                    std::span<uint8_t> upload, bool include_palette) {
    const uint32_t aligned = plan.AlignedSourceBytes();
    const bool copy_palette = include_palette && input.encoding == GpuImageEncoding::Palette8;
    const auto palette_bytes = copy_palette ? input.palette.size_bytes() : 0;
    if (!plan.source_bytes || plan.source_bytes > input.bytes.size() || aligned < plan.source_bytes ||
        (copy_palette && input.palette.size() != 256) ||
        aligned > upload.size() || palette_bytes > upload.size() - aligned)
        return false;
    std::memcpy(upload.data(), input.bytes.data(), plan.source_bytes);
    if (aligned > plan.source_bytes) std::memset(upload.data() + plan.source_bytes, 0, aligned - plan.source_bytes);
    if (copy_palette) std::memcpy(upload.data() + aligned, input.palette.data(), palette_bytes);
    return true;
}

inline bool CopyGpuImageDecodeInput(const GpuImageInput& input, std::span<uint8_t> upload) {
    const auto plan = PlanGpuImageDecode(input);
    return plan && CopyGpuImageDecodeInput(input, *plan, upload, true);
}
inline constexpr std::string_view GpuImageDecodeHlsl=R"(
ByteAddressBuffer encoded_image:register(t0);
ByteAddressBuffer palette_image:register(t1);
RWTexture2D<uint4> decoded_image:register(u0);
cbuffer DecodeDescription:register(b0) {
 uint width,height,encoding,pitch,xmask,ymask,palette_quads,morton;
};
uint source_byte(uint at){return (encoded_image.Load(at&~3u)>>((at&3u)*8u))&255u;}
uint deposit(uint value,uint mask){
 uint result=0u;
 while(mask){uint low=mask&(~mask+1u);if(value&1u)result|=low;value>>=1u;mask&=mask-1u;}
 return result;
}
uint spread_2d(uint value){
 value=(value|(value<<8u))&0x00ff00ffu;
 value=(value|(value<<4u))&0x0f0f0f0fu;
 value=(value|(value<<2u))&0x33333333u;
 return (value|(value<<1u))&0x55555555u;
}
uint morton_2d(uint x,uint y){
#ifdef TEMP_RECOMP_GPU_MORTON_REFERENCE
 return deposit(x,xmask)|deposit(y,ymask);
#else
 // The validated power-of-two rectangle shares interleaved low bits. Only
 // its longer axis has a remaining contiguous tail. Both axes fit14bits.
 uint common=min(width,height),low_mask=common-1u;
 uint shift=firstbithigh(common);
 return spread_2d(x&low_mask)|(spread_2d(y&low_mask)<<1u)|(((x|y)&~low_mask)<<shift);
#endif
}
uint expand5(uint x){return (x<<3u)|(x>>2u);}
uint expand6(uint x){return (x<<2u)|(x>>4u);}
uint4 palette_color(uint index){
 uint c=palette_image.Load(index*4u);
 return uint4((c>>16u)&255u,(c>>8u)&255u,c&255u,c>>24u);
}
void store_decoded(uint2 pixel,uint4 color){decoded_image[pixel]=color;}
[numthreads(8,8,1)]void main(uint3 thread:SV_DispatchThreadID){
 [branch] if(palette_quads){
  uint2 origin=thread.xy*2u;
  if(origin.x>=width||origin.y>=height)return;
  uint indices=encoded_image.Load(morton_2d(origin.x,origin.y));
  store_decoded(origin,palette_color(indices&255u));
  store_decoded(origin+uint2(1u,0u),palette_color((indices>>8u)&255u));
  store_decoded(origin+uint2(0u,1u),palette_color((indices>>16u)&255u));
  store_decoded(origin+uint2(1u,1u),palette_color(indices>>24u));
  return;
 }
 [branch] if(thread.x>=width||thread.y>=height)return;
 uint unit=encoding<=1u?4u:(encoding<=5u||encoding==9u?2u:1u);
#ifdef TEMP_RECOMP_GPU_MORTON_REFERENCE
 uint at=morton?(deposit(thread.x,xmask)|deposit(thread.y,ymask))*unit:thread.y*pitch+thread.x*unit;
#else
 uint at;
 [branch] if(morton)at=morton_2d(thread.x,thread.y)*unit;
 else at=thread.y*pitch+thread.x*unit;
#endif
 uint p=source_byte(at),q=0u;
 [branch] if(unit>=2u)q=source_byte(at+1u);
 uint s=p|(q<<8u);uint4 color=uint4(0u,0u,0u,255u);
 [branch] if(encoding<=1u)color=uint4(source_byte(at+2u),q,p,encoding==0u?source_byte(at+3u):255u);
 else if(encoding==2u)color=uint4(expand5(s>>11u),expand6((s>>5u)&63u),expand5(s&31u),255u);
 else if(encoding==3u||encoding==4u)color=uint4(expand5((s>>10u)&31u),expand5((s>>5u)&31u),expand5(s&31u),encoding==4u||(s&32768u)?255u:0u);
 else if(encoding==5u)color=uint4(((s>>8u)&15u)*17u,((s>>4u)&15u)*17u,(s&15u)*17u,(s>>12u)*17u);
 else if(encoding==6u)color=uint4(p,p,p,255u);
 else if(encoding==7u)color=uint4(p,p,p,p);
 else if(encoding==8u)color=uint4(255u,255u,255u,p);
 else if(encoding==9u)color=uint4(p,p,p,q);
 else [branch] if(encoding==10u)color=palette_color(p);
 store_decoded(thread.xy,color);
}
)";
// Both policies execute on the GPU. The reference retains the original bit
// deposit loops; the default uses fixed integer operations. No per-draw policy
// work or alternate image storage is needed. Source text keys the shader cache.
inline std::string_view GpuImageDecodeShader(const char*value=nullptr){
    if(!value||std::string_view(value)=="1")return GpuImageDecodeHlsl;
    if(std::string_view(value)=="0"){
        static const std::string reference=std::string("#define TEMP_RECOMP_GPU_MORTON_REFERENCE\n")+std::string(GpuImageDecodeHlsl);
        return reference;
    }
    throw std::invalid_argument("TEMP_RECOMP_GPU_MORTON must be0or1");
}
// A one-layer UAV view maps z=0 to its first array slice. Keep the normal
// decoder source and cache key byte-exact, and reuse its complete decode body.
inline std::string_view GpuImageDecodeArraySliceShader(const char* value=nullptr) {
    const auto ordinary = GpuImageDecodeShader(value);
    static const auto shader = [] {
        constexpr std::string_view texture = "RWTexture2D<uint4>";
        constexpr std::string_view store = "decoded_image[pixel]";
        constexpr auto type_at = GpuImageDecodeHlsl.find(texture);
        constexpr auto store_at = GpuImageDecodeHlsl.find(store);
        static_assert(type_at != std::string_view::npos && store_at != std::string_view::npos && type_at < store_at);
        std::string sliced(GpuImageDecodeHlsl);
        sliced.replace(store_at, store.size(), "decoded_image[uint3(pixel,0)]");
        sliced.replace(type_at, texture.size(), "RWTexture2DArray<uint4>");
        return sliced;
    }();
    if (ordinary == GpuImageDecodeHlsl) return shader;
    static const std::string reference = "#define TEMP_RECOMP_GPU_MORTON_REFERENCE\n" + shader;
    return reference;
}
} // namespace temp_recomp
