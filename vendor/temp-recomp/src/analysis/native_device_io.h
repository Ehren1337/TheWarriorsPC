// Complete relocated hardware-status idioms, with independently resolved XDK
// device/ABI dependencies. No title identity, address or original byte payload.
#pragma once
#include <cstdint>
#include <span>
#include <optional>
namespace temp_recomp {
// DirectSoundGetSampleTime and its inlined form: one exact absolute32-bit MOV.
// Other audio registers, writes, prefixes and operand widths stay unsupported.
inline bool NativeAudioSampleLoad(std::span<const uint8_t>b){
 return b.size()==5&&b[0]==0xa1&&b[1]==0x0c&&b[2]==0x20&&b[3]==0x80&&b[4]==0xfe;
}
inline uint64_t NativeIoShapeHash(std::span<const uint8_t>b,int masked=-1){
 uint64_t h=14695981039346656037ull;
 for(unsigned i=0;i<b.size();++i)h=(h^(int(i)==masked?0:b[i]))*1099511628211ull;
 return h;
}
// Exact32-bit MOV-to-display-start encodings. Match the hardware address,
// not a title function or caller. Prefix/address-width changes stay unsupported.
inline std::optional<unsigned>NativeFramebufferStore(std::span<const uint8_t>b){
 const bool accumulator=b.size()==5&&b[0]==0xa3;
 const bool general=b.size()==6&&b[0]==0x89&&(b[1]&0xc7)==5;
 if(!accumulator&&!general)return {};
 const unsigned at=accumulator?1:2;
 const uint32_t address=uint32_t(b[at])|uint32_t(b[at+1])<<8|
     uint32_t(b[at+2])<<16|uint32_t(b[at+3])<<24;
 if(address!=0xfd600800u)return {};
 return accumulator?0u:unsigned((b[1]>>3)&7);
}
inline bool NativePollShape(std::span<const uint8_t>b,uint32_t begin,uint32_t&idle){
 if(b.size()!=39||begin>UINT32_MAX-39)return false;
 // Both complete layouts read the same three status words. One compares EAX
 // with EBX instead of TEST EAX,EAX. Keep those original comparisons/flags:
 // EBX need not be zero and the compiler must not infer it is.
 const auto hash=NativeIoShapeHash(b,38);
 if(hash!=0xa8962ab62f35ac09ull&&hash!=0x8b4e18c94b3369bfull)return false;
 const int64_t target=int64_t(begin)+39+int8_t(b[38]);
 if(target<int64_t(begin)+39||target>UINT32_MAX)return false;
 idle=uint32_t(target);return true;
}
inline bool NativeCacheShape(std::span<const uint8_t>b,uint32_t begin){
 return b.size()==41&&begin<=UINT32_MAX-41&&NativeIoShapeHash(b)==0x11c676388330dabcull;
}
// The display driver's HDTV pixel clock written inline (D3D8LTCG): the clock word to the RAMDAC at the
// register base + 0x680680, then bit 0 of +0x6806A0 flipped to latch it. Only this encoding, with ECX as
// the register base and EAX as the value; other registers, prefixes and widths stay unsupported.
inline bool NativeHdtvClockShape(std::span<const uint8_t>b){
 constexpr uint8_t shape[]={0x89,0x81,0x80,0x06,0x68,0x00,0x8b,0x81,0xa0,0x06,0x68,0x00,
                            0xf7,0xd0,0x83,0xe0,0x01,0x89,0x81,0xa0,0x06,0x68,0x00};
 if(b.size()!=sizeof(shape))return false;
 for(size_t i=0;i<sizeof(shape);++i)if(b[i]!=shape[i])return false;
 return true;
}
}
