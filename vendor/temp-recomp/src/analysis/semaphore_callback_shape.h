// Complete instruction-shape recognition. This does not install a callback hook.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
namespace temp_recomp {
struct SemaphoreCallbackMethod {
    uint32_t method=0,release=0,convert=0,set_error=0,release_import=0,convert_import=0,tls_index=0,handle_offset=0;
};
struct SemaphoreCallbackDispatch {uint32_t entry=0,vtable_offset=0;};
namespace semaphore_callback_detail {
struct Mask {uint32_t at,size;};
template<size_t N,size_t M>
inline bool Match(std::span<const uint8_t>bytes,const uint8_t(&pattern)[N],const Mask(&masks)[M]){
    if(bytes.size()!=N)return false;
    for(uint32_t i=0;i<N;++i){bool masked=false;for(auto m:masks)masked|=i>=m.at&&i<m.at+m.size;if(!masked&&bytes[i]!=pattern[i])return false;}return true;
}
inline uint32_t Word(std::span<const uint8_t>b,uint32_t at){return uint32_t(b[at])|uint32_t(b[at+1])<<8|uint32_t(b[at+2])<<16|uint32_t(b[at+3])<<24;}
inline uint32_t Relative(uint32_t at,uint32_t next,uint32_t displacement){const auto v=int64_t(at)+next+int64_t(int32_t(displacement));return v>=0x10000&&v<=UINT32_MAX?uint32_t(v):0;}
inline constexpr uint8_t Method[]{0x8b,0x41,0,0x6a,0,0x6a,1,0x50,0xe8,0,0,0,0,0x48,0xf7,0xd8,0x1b,0xc0,0x40,0xc3};
inline constexpr Mask MethodMask[]{{2,1},{9,4}};
inline constexpr uint8_t Release[]{0xff,0x74,0x24,0x0c,0xff,0x74,0x24,0x0c,0xff,0x74,0x24,0x0c,0xff,0x15,0,0,0,0,0x85,0xc0,0x7c,5,0x33,0xc0,0x40,0xeb,8,0x50,0xe8,0,0,0,0,0x33,0xc0,0xc2,0x0c,0};
inline constexpr Mask ReleaseMask[]{{14,4},{29,4}};
inline constexpr uint8_t Convert[]{0xff,0x74,0x24,4,0xff,0x15,0,0,0,0,0x8b,0xd0,0x52,0xe8,0,0,0,0,0x8b,0xc2,0xc2,4,0};
inline constexpr Mask ConvertMask[]{{6,4},{14,4}};
inline constexpr uint8_t SetError[]{0x64,0x0f,0xb6,5,0x24,0,0,0,0x3c,2,0x73,6,0x64,0xa1,0x28,0,0,0,0x64,0x8b,0x0d,4,0,0,0,0xa1,0,0,0,0,0x8b,4,0x81,0x8b,0x4c,0x24,4,0x89,0x88,8,0,0,0,0xc2,4,0};
inline constexpr Mask SetErrorMask[]{{26,4}};
inline constexpr uint8_t Dispatch[]{0x8b,0x4c,0x24,4,0x8b,1,0xff,0x60,0};
inline constexpr Mask DispatchMask[]{{8,1}};
}
// Read provides exact file-backed spans. Import validates membership in the
// executable's actual terminated kernel import table, not just a numeric word.
template<class Read,class Import>
inline std::optional<SemaphoreCallbackMethod> RecognizeSemaphoreCallbackMethod(uint32_t entry,uint32_t tls_index,Read&&read,Import&&import){
    using namespace semaphore_callback_detail;
    auto method=read(entry,sizeof(Method));if(!Match(method,Method,MethodMask)||method[2]<4||method[2]>124||method[2]%4)return {};
    SemaphoreCallbackMethod out;out.method=entry;out.handle_offset=method[2];out.release=Relative(entry,13,Word(method,9));
    auto release=read(out.release,sizeof(Release));if(!Match(release,Release,ReleaseMask))return {};
    out.release_import=Word(release,14);if(!import(out.release_import,222))return {};
    out.convert=Relative(out.release,33,Word(release,29));auto convert=read(out.convert,sizeof(Convert));if(!Match(convert,Convert,ConvertMask))return {};
    out.convert_import=Word(convert,6);if(!import(out.convert_import,301))return {};
    out.set_error=Relative(out.convert,18,Word(convert,14));auto setter=read(out.set_error,sizeof(SetError));
    if(!Match(setter,SetError,SetErrorMask)||!tls_index||Word(setter,26)!=tls_index)return {};out.tls_index=tls_index;
    const std::array<std::pair<uint32_t,uint32_t>,4>ranges{{{out.method,sizeof(Method)},{out.release,sizeof(Release)},{out.convert,sizeof(Convert)},{out.set_error,sizeof(SetError)}}};
    for(size_t n=0;n<ranges.size();++n){const auto[a,z]=ranges[n];if(a<0x10000||uint64_t(a)+z>0x100000000ull)return {};
        for(size_t j=0;j<n;++j){const auto[b,y]=ranges[j];if(uint64_t(a)<uint64_t(b)+y&&uint64_t(b)<uint64_t(a)+z)return {};}
        for(uint32_t word:{out.release_import,out.convert_import,out.tls_index})if(uint64_t(word)<uint64_t(a)+z&&uint64_t(a)<uint64_t(word)+4)return {};
    }
    if(tls_index%4||out.release_import%4||out.convert_import%4||out.release_import==out.convert_import)return {};
    for(uint32_t cell:{out.release_import,out.convert_import})if(uint64_t(tls_index)<uint64_t(cell)+4&&uint64_t(cell)<uint64_t(tls_index)+4)return {};
    return out;
}
inline std::optional<SemaphoreCallbackDispatch> RecognizeSemaphoreCallbackDispatch(uint32_t entry,std::span<const uint8_t>bytes){
    using namespace semaphore_callback_detail;
    if(entry<0x10000||uint64_t(entry)+sizeof(Dispatch)>0x100000000ull||!Match(bytes,Dispatch,DispatchMask)||bytes[8]>124||bytes[8]%4)return {};
    return SemaphoreCallbackDispatch{entry,bytes[8]};
}
}
