// Bounded diagnostic event order. Actual drain bytes are distinct from native reservations.
#pragma once
#include "queue_capture_scope.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <vector>
namespace temp_recomp {
struct QueueTimelineEvent {
 QueueCaptureReason reason=QueueCaptureReason::Frame;
 uint32_t end=0,token=0,parent=0,upload=0,argument=0,completed=0,thread=0,payload=0;
 enum Field {Read,Push,Threshold,Scratch,ScratchBytes,Primitive,Mask,VertexWords,Compact,VscHashLow,VscHashHigh,AttrHashLow,AttrHashHigh,Mxcsr,Reserved0,Reserved1,Fields};
 std::array<uint32_t,Fields>state{};
 std::vector<uint32_t>words;
};
struct QueueTimeline {
 static constexpr size_t Limit=64u*1024*1024,MaxEvents=131072,MaxWords=0x80000;
 uint32_t begin_frame=0,end_frame=0,upload_count=0,idle_walks=0;
 std::vector<QueueTimelineEvent>events;
private:
 size_t bytes_=0;
 struct Writer {std::vector<uint8_t>bytes;void U32(uint32_t n){if(bytes.size()>Limit-4)throw std::length_error("Queue timeline byte limit");for(unsigned i=0;i<4;++i)bytes.push_back(uint8_t(n>>(8*i)));}};
 struct Reader {std::span<const uint8_t>bytes;size_t at=0;uint32_t U32(){if(bytes.size()-at<4)throw std::invalid_argument("Truncated queue timeline");uint32_t n=0;for(unsigned i=0;i<4;++i)n|=uint32_t(bytes[at++])<<(8*i);return n;}};
 static uint64_t Hash(std::span<const uint8_t>bytes){uint64_t h=1469598103934665603ull;for(auto b:bytes)h=(h^b)*1099511628211ull;return h;}
public:
 void Add(QueueTimelineEvent event){const size_t n=104+event.words.size()*4;if(events.size()>=MaxEvents||event.words.size()>MaxWords||n>Limit||bytes_>Limit-n)throw std::length_error("Queue timeline capture limit");events.push_back(std::move(event));bytes_+=n;}
 void Validate()const{
  if(events.empty()||events.size()>MaxEvents||end_frame!=begin_frame+1)throw std::invalid_argument("Queue timeline frame range");std::vector<uint32_t>stack;uint32_t uploads=0;
  for(size_t i=0;i<events.size();++i){const auto&e=events[i];const auto reason=uint32_t(e.reason);
   if(reason<1||reason>uint32_t(QueueCaptureReason::ImmediateEnd)||e.end>1||e.completed>1||!e.thread||e.thread>64||e.payload>1||e.state[QueueTimelineEvent::Reserved0]||e.state[QueueTimelineEvent::Reserved1]||e.words.size()>MaxWords)throw std::invalid_argument("Queue event shape");
   if(!e.end){if(e.reason==QueueCaptureReason::Frame&&i!=0)throw std::invalid_argument("Nested queue frame");uint32_t active_upload=0;for(auto it=stack.rbegin();it!=stack.rend();++it)if(events[*it-1].reason==QueueCaptureReason::Upload){active_upload=events[*it-1].upload;break;}if(e.reason!=QueueCaptureReason::Upload&&e.upload!=active_upload)throw std::invalid_argument("Queue event upload link");if(e.token!=i+1||e.completed||e.parent!=(stack.empty()?0:stack.back()))throw std::invalid_argument("Queue event begin order");if(stack.empty()&&(i!=0||e.reason!=QueueCaptureReason::Frame))throw std::invalid_argument("Missing queue frame root");if(e.reason==QueueCaptureReason::Upload){if(e.upload!=++uploads||e.argument!=e.upload)throw std::invalid_argument("Queue upload sequence");}stack.push_back(e.token);}
   else{if(stack.empty()||e.token!=stack.back()||!e.completed)throw std::invalid_argument("Queue event completion order");const auto&begin=events[e.token-1];if(e.reason!=begin.reason||e.parent!=begin.parent||e.upload!=begin.upload||e.thread!=begin.thread||(e.reason!=QueueCaptureReason::Frame&&e.argument!=begin.argument))throw std::invalid_argument("Queue event identity differs");stack.pop_back();if(stack.empty()&&(i+1!=events.size()||e.reason!=QueueCaptureReason::Frame))throw std::invalid_argument("Queue frame ends early");}
   if(e.payload){if(e.end||e.reason!=QueueCaptureReason::Walk)throw std::invalid_argument("Unexpected queue event payload");const uint64_t begin=e.state[QueueTimelineEvent::Read],end=e.argument,base=e.state[QueueTimelineEvent::Scratch],bytes=e.state[QueueTimelineEvent::ScratchBytes];if(!begin||begin>end||begin<base||end>base+bytes||((begin|end)&3)||end-begin!=uint64_t(e.words.size())*4)throw std::invalid_argument("Queue drain payload span");}
   else if(!e.words.empty())throw std::invalid_argument("Unlabelled queue payload");
  }
  if(!stack.empty()||uploads!=upload_count||events.front().argument!=begin_frame||events.back().argument!=end_frame)throw std::invalid_argument("Queue timeline incomplete");
 }
 std::vector<uint8_t>Encode()const{
  Validate();Writer out;for(auto n:{begin_frame,end_frame,upload_count,idle_walks,uint32_t(events.size())})out.U32(n);
  for(const auto&e:events){for(auto n:{uint32_t(e.reason),e.end,e.token,e.parent,e.upload,e.argument,e.completed,e.thread,e.payload})out.U32(n);for(auto n:e.state)out.U32(n);out.U32(uint32_t(e.words.size()));for(auto n:e.words)out.U32(n);}
  Writer file;file.U32(0x55515254);file.U32(0x00455545);file.U32(1);file.U32(uint32_t(out.bytes.size()));const auto hash=Hash(out.bytes);file.U32(uint32_t(hash));file.U32(uint32_t(hash>>32));file.bytes.insert(file.bytes.end(),out.bytes.begin(),out.bytes.end());return std::move(file.bytes);
 }
 static QueueTimeline Decode(std::span<const uint8_t>bytes){
  if(bytes.size()>Limit+24)throw std::length_error("Queue timeline file limit");Reader h{bytes};if(h.U32()!=0x55515254||h.U32()!=0x00455545||h.U32()!=1)throw std::invalid_argument("Queue timeline magic/version");auto size=h.U32();uint64_t hash=h.U32();hash|=uint64_t(h.U32())<<32;if(size!=bytes.size()-24||Hash(bytes.subspan(24))!=hash)throw std::invalid_argument("Queue timeline length/checksum");Reader r{bytes.subspan(24)};QueueTimeline out;out.begin_frame=r.U32();out.end_frame=r.U32();out.upload_count=r.U32();out.idle_walks=r.U32();auto count=r.U32();if(!count||count>MaxEvents||uint64_t(count)*104>r.bytes.size()-r.at)throw std::length_error("Queue timeline event count");
  for(uint32_t i=0;i<count;++i){QueueTimelineEvent e;e.reason=QueueCaptureReason(r.U32());for(auto*p:{&e.end,&e.token,&e.parent,&e.upload,&e.argument,&e.completed,&e.thread,&e.payload})*p=r.U32();for(auto&n:e.state)n=r.U32();auto words=r.U32();if(words>MaxWords||uint64_t(words)*4>r.bytes.size()-r.at)throw std::length_error("Queue timeline payload count");e.words.resize(words);for(auto&n:e.words)n=r.U32();out.Add(std::move(e));}if(r.at!=r.bytes.size())throw std::invalid_argument("Trailing queue timeline bytes");out.Validate();return out;
 }
 void Save(const std::filesystem::path&path)const{auto temporary=std::filesystem::path(path.wstring()+L".tmp");if(std::filesystem::exists(path)||std::filesystem::exists(temporary))throw std::invalid_argument("Queue timeline output exists");auto bytes=Encode();std::ofstream out(temporary,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();if(!out)throw std::runtime_error("Queue timeline write failed");std::filesystem::rename(temporary,path);}
 static QueueTimeline Load(const std::filesystem::path&path){auto size=std::filesystem::file_size(path);if(size>Limit+24)throw std::length_error("Queue timeline file limit");std::ifstream in(path,std::ios::binary);std::vector<uint8_t>bytes(size);in.read(reinterpret_cast<char*>(bytes.data()),bytes.size());if(!in||in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Queue timeline read failed");return Decode(bytes);}
};
} // namespace temp_recomp
