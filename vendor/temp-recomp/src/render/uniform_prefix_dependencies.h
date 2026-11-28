// Exact dependency classification for supported constant-only queued prefixes.
// Other packets remain recorded but never masquerade as self-contained uploads.
#pragma once
#include "runtime/uniform_record.h"
#include <span>
namespace temp_recomp {
enum class UniformPrefixKind:uint8_t{Constants,OtherMethod,InvalidHeader,Truncated,InvalidNativeRecord};
struct UniformPrefixDependency {UniformPrefixKind kind=UniformPrefixKind::Constants;uint32_t packets=0,words=0,unsupported_method=0;size_t offset=0;};
inline UniformPrefixDependency ClassifyUniformPrefix(std::span<const uint32_t>prefix,uint32_t vectors,uint32_t constant_push,uint32_t constant_method){
 UniformPrefixDependency out;size_t at=0;
 auto fail=[&](UniformPrefixKind kind,uint32_t method=0){out.kind=kind;out.offset=at;out.unsupported_method=method;return out;};
 while(at<prefix.size()){
  const auto head=prefix[at];
  if(head==TEMP_UNIFORM_RECORD_KIND){if(prefix.size()-at<3)return fail(UniformPrefixKind::Truncated);auto bytes=temp_uniform_record_bytes(prefix[at+1],prefix[at+2],vectors);if(!bytes||(prefix[at+2]&3))return fail(UniformPrefixKind::InvalidNativeRecord);if(bytes/4>prefix.size()-at)return fail(UniformPrefixKind::Truncated);++out.packets;out.words+=prefix[at+2];at+=bytes/4;continue;}
  if(head==constant_push&&prefix.size()-at>=3){const auto hdr=prefix[at+2],n=hdr>>18;if((hdr&0x1ffc)==constant_method){if(uint64_t(n)+3>prefix.size()-at)return fail(UniformPrefixKind::Truncated);++out.packets;out.words+=n;at+=3+n;continue;}}
  const auto count=(head>>18)&0x7ff,method=head&0x1ffc;
  if(head&0xa0030003)return fail(UniformPrefixKind::InvalidHeader,method);
  if(uint64_t(count)+1>prefix.size()-at)return fail(UniformPrefixKind::Truncated,method);
  return fail(UniformPrefixKind::OtherMethod,method);
 }
 out.offset=at;return out;
}
} // namespace temp_recomp
