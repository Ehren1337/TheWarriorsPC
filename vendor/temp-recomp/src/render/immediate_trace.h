// Optional CPU vertex replay inputs. Owns bits; no host pointers or GPU resources.
#pragma once
#include "queue_timeline.h"
#include <cstring>
namespace temp_recomp {
struct ImmediateSnapshot {
 uint32_t event=0,primitive=0,mask=0,mxcsr=0;
 std::array<uint32_t,64>attributes{};
 std::vector<uint32_t>vertices;
};
struct ImmediateTrace {
 static constexpr size_t Limit=64u*1024*1024,MaxSnapshots=32768,MaxWords=0x80000;
 std::vector<ImmediateSnapshot>snapshots;
private:
 size_t bytes_=0;
 static uint64_t Hash(std::span<const uint8_t>v){uint64_t h=1469598103934665603ull;for(auto b:v)h=(h^b)*1099511628211ull;return h;}
 static bool Needed(QueueCaptureReason r){return r==QueueCaptureReason::Frame||r==QueueCaptureReason::Walk||r==QueueCaptureReason::ImmediateBegin||r==QueueCaptureReason::ImmediateEnd;}
public:
 void Add(ImmediateSnapshot s){size_t bytes=276+s.vertices.size()*4;if(snapshots.size()>=MaxSnapshots||s.vertices.size()>MaxWords||bytes>Limit||bytes_>Limit-bytes)throw std::length_error("Immediate trace limit");snapshots.push_back(std::move(s));bytes_+=bytes;}
 void Validate()const{uint32_t previous=0;if(snapshots.empty()||snapshots.size()>MaxSnapshots)throw std::invalid_argument("Empty/large immediate trace");for(const auto&s:snapshots){if(!s.event||s.event<=previous||s.mask>65535||s.vertices.size()>MaxWords||s.vertices.size()%64||s.mxcsr&~0xffffu)throw std::invalid_argument("Immediate snapshot shape/order");previous=s.event;}}
 void ValidateLinked(const QueueTimeline&q)const{Validate();q.Validate();size_t n=0;for(size_t i=0;i<q.events.size();++i){const auto&e=q.events[i];if(!Needed(e.reason))continue;if(n>=snapshots.size())throw std::invalid_argument("Missing immediate snapshot");const auto&s=snapshots[n++];using E=QueueTimelineEvent;if(s.event!=i+1||s.primitive!=e.state[E::Primitive]||s.mask!=e.state[E::Mask]||s.mxcsr!=e.state[E::Mxcsr]||s.vertices.size()!=e.state[E::VertexWords]||e.state[E::Compact])throw std::invalid_argument("Immediate queue link differs");uint64_t h=1469598103934665603ull;for(auto w:s.attributes)for(unsigned j=0;j<4;++j)h=(h^uint8_t(w>>(8*j)))*1099511628211ull;if(uint32_t(h)!=e.state[E::AttrHashLow]||uint32_t(h>>32)!=e.state[E::AttrHashHigh])throw std::invalid_argument("Immediate attribute bits/hash differ");}if(n!=snapshots.size())throw std::invalid_argument("Unexpected immediate snapshot");}
 std::vector<uint8_t>Encode()const{Validate();std::vector<uint8_t>payload;auto put=[&](uint32_t n){if(payload.size()>Limit-4)throw std::length_error("Immediate file limit");for(unsigned j=0;j<4;++j)payload.push_back(uint8_t(n>>(8*j)));};put(uint32_t(snapshots.size()));for(const auto&s:snapshots){for(auto n:{s.event,s.primitive,s.mask,s.mxcsr,uint32_t(s.vertices.size())})put(n);for(auto n:s.attributes)put(n);for(auto n:s.vertices)put(n);}std::vector<uint8_t>out;auto header=[&](uint32_t n){for(unsigned j=0;j<4;++j)out.push_back(uint8_t(n>>(8*j)));};header(0x45565254);header(0x00585452);header(1);header(uint32_t(payload.size()));auto hash=Hash(payload);header(uint32_t(hash));header(uint32_t(hash>>32));out.insert(out.end(),payload.begin(),payload.end());return out;}
 static ImmediateTrace Decode(std::span<const uint8_t>data){if(data.size()>Limit+24)throw std::length_error("Immediate file limit");size_t at=0;auto get=[&](){if(data.size()-at<4)throw std::invalid_argument("Truncated immediate file");uint32_t n=0;for(unsigned j=0;j<4;++j)n|=uint32_t(data[at++])<<(8*j);return n;};if(get()!=0x45565254||get()!=0x00585452||get()!=1)throw std::invalid_argument("Immediate magic/version");auto size=get();uint64_t hash=get();hash|=uint64_t(get())<<32;if(size!=data.size()-24||Hash(data.subspan(24))!=hash)throw std::invalid_argument("Immediate length/checksum");auto count=get();if(!count||count>MaxSnapshots||uint64_t(count)*276>data.size()-at)throw std::invalid_argument("Immediate snapshot count");ImmediateTrace out;for(uint32_t i=0;i<count;++i){ImmediateSnapshot s;s.event=get();s.primitive=get();s.mask=get();s.mxcsr=get();auto n=get();if(n>MaxWords||uint64_t(n)*4+256>data.size()-at)throw std::invalid_argument("Immediate word count");for(auto&w:s.attributes)w=get();s.vertices.resize(n);for(auto&w:s.vertices)w=get();out.Add(std::move(s));}if(at!=data.size())throw std::invalid_argument("Trailing immediate data");out.Validate();return out;}
 void Save(const std::filesystem::path&p)const{auto tmp=p;tmp+=L".tmp";if(std::filesystem::exists(p)||std::filesystem::exists(tmp))throw std::invalid_argument("Immediate output exists");auto data=Encode();std::ofstream f(tmp,std::ios::binary);f.write(reinterpret_cast<const char*>(data.data()),data.size());f.close();if(!f)throw std::runtime_error("Immediate write failed");std::filesystem::rename(tmp,p);}
 static ImmediateTrace Load(const std::filesystem::path&p){auto size=std::filesystem::file_size(p);if(size>Limit+24)throw std::length_error("Immediate file limit");std::ifstream f(p,std::ios::binary);std::vector<uint8_t>data(size);f.read(reinterpret_cast<char*>(data.data()),size);if(!f||f.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Immediate read failed");return Decode(data);}
};
} // namespace temp_recomp
