// Bounded, pointer-free CPU upload inputs. No renderer or console decoder dependency.
#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <vector>
namespace temp_recomp {
struct UniformUploadCall {
 // Addresses are observed guest values for diagnosis, never host pointers.
 enum Field {Caller,First,Words,Source,Stack,Cursor,Threshold,ReadCursor,Scratch,ScratchBytes,Device,DeviceBytes,SourcePhysical,StackPhysical,DevicePhysical,ScratchPhysical,MxcsrBefore,MxcsrAfter,CentreShift,AfterCursor,AfterReadCursor,Completed,ImmediatePrimitive,ImmediateMask,FieldCount,Reserved0=ImmediatePrimitive,Reserved1=ImmediateMask};
 std::array<uint32_t,FieldCount>meta{};
 // 8GPR,9flags/control,FCW,FSW,MXCSR,8x87,8MMX,8XMM; bit patterns only.
 std::array<uint32_t,84>before{},after{};
 std::vector<uint32_t>values,prefix;
};
struct UniformUploadTrace {
 static constexpr size_t Limit=64u*1024*1024,MaxCalls=32768,MaxWords=768;
 uint32_t file_version=2,begin_frame=0,end_frame=0;
 std::array<std::array<uint32_t,4>,192>initial{},final{};
 std::vector<UniformUploadCall>calls;
private:
 size_t added_bytes_=sizeof(initial)+sizeof(final);
public:
 size_t Bytes()const{size_t n=sizeof(initial)+sizeof(final);for(const auto&c:calls)n+=sizeof(c.meta)+sizeof(c.before)+sizeof(c.after)+(c.values.size()+c.prefix.size())*4;return n;}
 void Add(UniformUploadCall call){const size_t n=sizeof(call.meta)+sizeof(call.before)+sizeof(call.after)+(call.values.size()+call.prefix.size())*4;if(calls.size()>=MaxCalls||call.values.size()>MaxWords||call.prefix.size()>0x80000||n>Limit||added_bytes_>Limit-n)throw std::length_error("Uniform trace capture limit");calls.push_back(std::move(call));added_bytes_+=n;}
private:
 static bool ValidPrefix(const UniformUploadCall&c,uint32_t version){
  if(version==1)return c.prefix.empty()&&!c.meta[UniformUploadCall::ImmediatePrimitive]&&!c.meta[UniformUploadCall::ImmediateMask];
  const uint32_t begin=c.meta[UniformUploadCall::ReadCursor],end=c.meta[UniformUploadCall::Cursor];
  return begin<=end&&!((begin|end)&3)&&uint64_t(c.prefix.size())*4==uint64_t(end)-begin&&c.prefix.size()<=0x80000&&c.meta[UniformUploadCall::ImmediatePrimitive]<=10&&c.meta[UniformUploadCall::ImmediateMask]<=65535;
 }
 struct Output {
  std::vector<uint8_t>data;
  void U32(uint32_t n){if(data.size()>Limit-4)throw std::length_error("Uniform trace file limit");for(unsigned i=0;i<4;++i)data.push_back(uint8_t(n>>(8*i)));}
  template<size_t N>void Array(const std::array<uint32_t,N>&v){for(auto n:v)U32(n);}
 };
 struct Input {
  std::span<const uint8_t>data;size_t at=0;
  uint32_t U32(){if(data.size()-at<4)throw std::invalid_argument("Truncated uniform trace");uint32_t n=0;for(unsigned i=0;i<4;++i)n|=uint32_t(data[at++])<<(8*i);return n;}
  template<size_t N>void Array(std::array<uint32_t,N>&v){for(auto&n:v)n=U32();}
 };
 static uint64_t Hash(std::span<const uint8_t>data){uint64_t h=1469598103934665603ull;for(auto n:data)h=(h^n)*1099511628211ull;return h;}
public:
 std::vector<uint8_t>Encode()const{
  if((file_version!=1&&file_version!=2)||calls.empty()||calls.size()>MaxCalls||end_frame!=begin_frame+1)throw std::invalid_argument("Uniform trace requires one complete producer frame");
  Output body;body.U32(begin_frame);body.U32(end_frame);for(const auto&v:initial)body.Array(v);for(const auto&v:final)body.Array(v);body.U32(uint32_t(calls.size()));
  for(const auto&c:calls){if(c.values.size()!=c.meta[UniformUploadCall::Words]||c.values.size()>MaxWords||!c.meta[UniformUploadCall::Completed]||!ValidPrefix(c,file_version))throw std::invalid_argument("Incomplete uniform call");body.Array(c.meta);body.Array(c.before);body.Array(c.after);for(auto n:c.values)body.U32(n);if(file_version>=2){body.U32(uint32_t(c.prefix.size()));for(auto n:c.prefix)body.U32(n);}}
  Output file;file.U32(0x50555254);file.U32(0x004c4c43);file.U32(file_version);file.U32(uint32_t(body.data.size()));const auto hash=Hash(body.data);file.U32(uint32_t(hash));file.U32(uint32_t(hash>>32));file.data.insert(file.data.end(),body.data.begin(),body.data.end());return std::move(file.data);
 }
 static UniformUploadTrace Decode(std::span<const uint8_t>data){
  if(data.size()>Limit+24)throw std::length_error("Uniform trace file limit");Input header{data};if(header.U32()!=0x50555254||header.U32()!=0x004c4c43)throw std::invalid_argument("Uniform trace magic");const auto version=header.U32();if(version!=1&&version!=2)throw std::invalid_argument("Uniform trace version");auto size=header.U32();uint64_t hash=header.U32();hash|=uint64_t(header.U32())<<32;if(size!=data.size()-24||Hash(data.subspan(24))!=hash)throw std::invalid_argument("Uniform trace length/checksum");Input in{data.subspan(24)};UniformUploadTrace out;out.file_version=version;out.begin_frame=in.U32();out.end_frame=in.U32();if(out.end_frame!=out.begin_frame+1)throw std::invalid_argument("Uniform trace frame range");for(auto&v:out.initial)in.Array(v);for(auto&v:out.final)in.Array(v);auto count=in.U32();if(!count||count>MaxCalls)throw std::length_error("Uniform trace call count");if(uint64_t(count)*(UniformUploadCall::FieldCount+168)*4>in.data.size()-in.at)throw std::length_error("Uniform trace count exceeds file");
  for(uint32_t i=0;i<count;++i){UniformUploadCall c;in.Array(c.meta);in.Array(c.before);in.Array(c.after);auto n=c.meta[UniformUploadCall::Words];if(n>MaxWords||uint64_t(n)*4>in.data.size()-in.at||!c.meta[UniformUploadCall::Completed])throw std::invalid_argument("Uniform trace call shape");c.values.resize(n);for(auto&v:c.values)v=in.U32();if(version>=2){auto words=in.U32();if(words>0x80000||uint64_t(words)*4>in.data.size()-in.at)throw std::length_error("Uniform trace prefix limit");c.prefix.resize(words);for(auto&v:c.prefix)v=in.U32();}if(!ValidPrefix(c,version))throw std::invalid_argument("Uniform trace prefix shape");out.Add(std::move(c));}if(in.at!=in.data.size())throw std::invalid_argument("Trailing uniform trace data");return out;
 }
 void Save(const std::filesystem::path&path)const{auto temp=std::filesystem::path(path.wstring()+L".tmp");if(std::filesystem::exists(path)||std::filesystem::exists(temp))throw std::invalid_argument("Uniform trace file exists");auto bytes=Encode();std::ofstream out(temp,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();if(!out)throw std::runtime_error("Uniform trace write failed");std::filesystem::rename(temp,path);}
 static UniformUploadTrace Load(const std::filesystem::path&path){auto size=std::filesystem::file_size(path);if(size>Limit+24)throw std::length_error("Uniform trace file limit");std::ifstream in(path,std::ios::binary);std::vector<uint8_t>data(size);in.read(reinterpret_cast<char*>(data.data()),data.size());if(!in||in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Uniform trace read failed");return Decode(data);}
};
} // namespace temp_recomp
