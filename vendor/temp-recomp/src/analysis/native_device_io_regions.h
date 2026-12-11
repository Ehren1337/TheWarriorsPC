#pragma once
#include "analysis.h"
#include "native_device_io.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
namespace temp_recomp {
enum class NativeIoKind { Poll,Cache,Framebuffer,Clock };
struct NativeIoRegion { NativeIoKind kind; uint32_t begin,end; };
class NativeDeviceIoRegions {
 const Analysis&a_;
 std::vector<NativeIoRegion> regions_;
 std::span<const uint8_t> Bytes(uint32_t at,unsigned count)const{
  const auto off=a_.img.Offset(at);const auto*s=a_.img.SectionAt(at);
  if(off<0||!s||uint64_t(off)+count>a_.img.file.size()||uint64_t(at)+count>uint64_t(s->va)+s->rsize)return {};
  return {a_.img.file.data()+off,count};
 }
 bool Closed(uint32_t begin,uint32_t end,std::span<const unsigned>offsets,bool cache=false)const{
  auto refuse=[&](const char*why,uint32_t pc){if(std::getenv("TEMP_RECOMP_DEVICE_IO_DIAG"))std::fprintf(stderr,"native device I/O refusal %08X..%08X: %s at %08X\n",begin,end,why,pc);return false;};
  auto inside=[&](uint32_t pc){return pc>begin&&pc<end;};
  // Exact cache idiom jumps over four identity-padding bytes. Gap filling may
  // invent an entry there; only globally unreferenced, undeclared padding guesses
  // are admissible. Their original wrappers remain emitted. Real entries reject.
  for(auto it=a_.functions.upper_bound(begin);it!=a_.functions.end()&&*it<end;++it)
   if(!(cache&&*it>=begin+25&&*it<begin+29&&a_.speculative_gap_entries.count(*it)))return refuse("function entry",*it);
  for(auto pc:a_.continuations)if(inside(pc))return refuse("continuation",pc);
  for(const auto&[pc,in]:a_.insns_)if((in.flow==Flow::Jmp||in.flow==Flow::Jcc||in.flow==Flow::Call)&&inside(in.target)&&!(pc>=begin&&pc<end))return refuse("external edge",pc);
  for(const auto&[pc,table]:a_.jump_tables)for(auto target:table.targets)if(inside(target))return refuse("jump table",target);
  for(const auto&[pc,h]:a_.cfg.hooks){if(pc>=begin&&pc<end)return refuse("hook/data",pc);for(auto*e:{&h.on_true,&h.on_false})if(e->set&&!e->ret&&inside(e->to))return refuse("hook exit",e->to);}
  for(const auto&[n,pc]:a_.cfg.data)if(pc>=begin&&pc<end)return refuse("hook/data",pc);
  for(const auto&[n,pc]:a_.cfg.symbols)if(inside(pc))return refuse("symbol",pc);
  for(auto offset:offsets)if(!a_.InsnAt(begin+offset))return refuse("instruction boundary",begin+offset);
  return true;
 }
public:
 explicit NativeDeviceIoRegions(const Analysis&a):a_(a){
  // The display driver's clock: no D3D device dependency.
  constexpr unsigned clock_offsets[]={0,6,12,14,17};
  for(const auto&[pc,in]:a.insns_){
   auto prefix=Bytes(pc,2);
   if(!prefix.empty()&&prefix[0]==0x89&&prefix[1]==0x81&&NativeHdtvClockShape(Bytes(pc,23))&&
      Closed(pc,pc+23,clock_offsets))
    regions_.push_back({NativeIoKind::Clock,pc,pc+23});
  }
  const auto kick=a.cfg.symbols.find("CDevice_KickOff"),device=a.cfg.data.find("D3D_Device");
  const auto version=a.cfg.layout.find("VertexShader_RecordVersion");const auto abi=a.cfg.abi.find("CDevice_KickOff");
  if(kick==a.cfg.symbols.end()||!kick->second||device==a.cfg.data.end()||!device->second||
     version==a.cfg.layout.end()||version->second!=5849||abi==a.cfg.abi.end()||
     abi->second!=std::vector<std::string>{"edx"})return;
  constexpr unsigned poll_offsets[]={0,6,12,18,20,26,28,30,33,35,37};
  constexpr unsigned cache_offsets[]={0,5,11,17,23,29,39};
  for(const auto&[pc,in]:a.insns_){
   auto prefix=Bytes(pc,2);if(prefix.empty())continue;
   if(prefix[0]==0x8b&&prefix[1]==0x82&&pc>=5){
    auto*call=a.InsnAt(pc-5);uint32_t idle=0;
    if(call&&call->len==5&&call->flow==Flow::Call&&call->target==kick->second&&
       NativePollShape(Bytes(pc,39),pc,idle)&&a.InsnAt(idle)&&Closed(pc,pc+39,poll_offsets))
     regions_.push_back({NativeIoKind::Poll,pc,pc+39});
   }
   constexpr unsigned single_offset[]={0};
   if(NativeFramebufferStore(Bytes(pc,in.len))&&
      Closed(pc,pc+in.len,single_offset))
    regions_.push_back({NativeIoKind::Framebuffer,pc,pc+in.len});
   if(prefix[0]==0xb8&&prefix[1]==0&&NativeCacheShape(Bytes(pc,41),pc)&&Closed(pc,pc+41,cache_offsets,true))
    regions_.push_back({NativeIoKind::Cache,pc,pc+41});
  }
 }
 std::vector<NativeIoRegion> Find(uint32_t entry)const{
  if(a_.cfg.trace.count(entry))return {};
  const auto body=a_.Body(entry);std::vector<NativeIoRegion>result;
  for(const auto&r:regions_){
   bool owns=std::binary_search(body.begin(),body.end(),r.begin);
   if(!owns)continue;
   for(uint32_t pc=r.begin;pc<r.end;++pc)
    if(!(r.kind==NativeIoKind::Cache&&pc>=r.begin+25&&pc<r.begin+29)&&a_.InsnAt(pc)&&!std::binary_search(body.begin(),body.end(),pc))owns=false;
   if(owns)result.push_back(r);
  }
  return result;
 }
};
}
