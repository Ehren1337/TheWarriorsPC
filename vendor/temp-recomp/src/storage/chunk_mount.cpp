#include "chunk_mount.h"
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <map>
namespace temp_recomp::storage {
std::string ChunkMount::Key(const std::filesystem::path& p){auto s=p.generic_string();
#ifdef _WIN32
 for(char& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));
#endif
 return s;
}
std::string ChunkMount::RelativeKey(const std::filesystem::path& host)const{
 if(!host.is_absolute())return "../";
 auto path=Key(std::filesystem::weakly_canonical(host)),base=Key(source_);
 while(path.size()>1&&path.back()=='/')path.pop_back();
 while(base.size()>1&&base.back()=='/')base.pop_back();
 if(path==base)return {};
 auto prefix=base=="/"?base:base+"/";
 return path.starts_with(prefix)?path.substr(prefix.size()):"../";
}
ChunkMount::ChunkMount(const std::filesystem::path& source,const std::filesystem::path& packs,bool timings,ChunkOptions options){
 if(!source.is_absolute()||!packs.is_absolute())throw std::invalid_argument("Chunk roots must be absolute");
 source_=std::filesystem::canonical(source);packs_=std::filesystem::canonical(packs);
 if(!std::filesystem::is_directory(source_)||!std::filesystem::is_directory(packs_))throw std::invalid_argument("Chunk root is not a directory");
 store_=ChunkStore::Create(4u<<20,64u<<10,timings,options);
 auto directory=[&](const std::filesystem::path& relative){
  auto key=Key(relative);auto found=inventory_.find(key);
  if(found!=inventory_.end()){if(!found->second.info.directory)throw std::invalid_argument("Chunk file/directory collision");return;}
  auto path=packs_/relative;
  ChunkEntry info{relative.filename().string(),0,std::filesystem::last_write_time(path),true};
  inventory_.emplace(std::move(key),Node{std::move(info),path,relative});
 };
 directory({});
 for(const auto& entry:std::filesystem::recursive_directory_iterator(packs_)){
  if(entry.is_symlink())throw std::invalid_argument("Chunk pack links are unsupported");
  if(!entry.is_regular_file()||entry.path().extension()!=".zc")continue;
  auto relative=entry.path().lexically_relative(packs_);relative.replace_extension();
  for(auto parent=relative.parent_path();!parent.empty();parent=parent.parent_path())directory(parent);
  auto file=store_->Open(entry.path());
  ChunkEntry info{relative.filename().string(),file->Size(),entry.last_write_time(),false};
  if(!inventory_.emplace(Key(relative),Node{std::move(info),entry.path(),relative}).second)throw std::invalid_argument("Duplicate chunk file identity");
  payloads_.insert(Key(entry.path()));++files_;
 }
 if(!files_)throw std::invalid_argument("Empty chunk mount");
 for(const auto& [key,node]:inventory_)if(!node.relative.empty())children_[Key(node.relative.parent_path())].push_back(&node);
}
const ChunkEntry* ChunkMount::Find(const std::filesystem::path& host)const{
 auto found=inventory_.find(RelativeKey(host));return found==inventory_.end()?nullptr:&found->second.info;
}
std::unique_ptr<ChunkFile> ChunkMount::TryOpen(const std::filesystem::path& host)const{
 auto found=inventory_.find(RelativeKey(host));
 if(found==inventory_.end()||found->second.info.directory)return {};
 auto file=store_->Open(found->second.pack);
 if(file->Size()!=found->second.info.size)throw std::runtime_error("Chunk mount size changed; reload mount");
 return file;
}
std::vector<ChunkEntry> ChunkMount::List(const std::filesystem::path& host)const{
 auto key=RelativeKey(host);auto node=inventory_.find(key);
 if(node==inventory_.end()||!node->second.info.directory)throw std::invalid_argument("Unknown chunk directory");
 std::map<std::string,ChunkEntry> result;
 if(auto found=children_.find(key);found!=children_.end())for(const auto* child:found->second)result.emplace(Key(child->relative.filename()),child->info);
 std::error_code error;
 std::filesystem::directory_iterator at(host,error);
 if(error&&error!=std::errc::no_such_file_or_directory&&error!=std::errc::not_a_directory)throw std::filesystem::filesystem_error("Cannot list raw asset directory",host,error);
 for(const auto& entry:at){
  if((packs_!=source_&&Key(entry.path())==Key(packs_))||payloads_.contains(Key(entry.path())))continue;
  auto name=entry.path().filename().string();auto identity=Key(entry.path().filename());
  if(result.contains(identity))continue;
  bool dir=entry.is_directory();result.emplace(std::move(identity),ChunkEntry{name,dir?0:entry.file_size(),entry.last_write_time(),dir});
 }
 std::vector<ChunkEntry> output;output.reserve(result.size());for(auto& [identity,info]:result)output.push_back(std::move(info));
 std::sort(output.begin(),output.end(),[](const auto&a,const auto&b){return a.name<b.name;});return output;
}
}
