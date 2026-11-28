#pragma once
#include "zstd_chunks.h"
#include <filesystem>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
namespace temp_recomp::storage {
// An explicit, read-only overlay. Missing known packs fail rather than silently
// falling back. Files absent from the pack inventory remain ordinary host files.
struct ChunkEntry {
 std::string name;uint64_t size=0;std::filesystem::file_time_type modified;bool directory=false;
};
class ChunkMount final {
 std::filesystem::path source_,packs_;std::shared_ptr<ChunkStore> store_;
 struct Node {ChunkEntry info;std::filesystem::path pack,relative;};
 std::unordered_map<std::string,Node> inventory_;
 std::unordered_map<std::string,std::vector<const Node*>> children_;
 std::unordered_set<std::string> payloads_;size_t files_=0;
 static std::string Key(const std::filesystem::path&);
 std::string RelativeKey(const std::filesystem::path&)const;
public:
 ChunkMount(const std::filesystem::path& source,const std::filesystem::path& packs,bool timings=false,ChunkOptions options={});
 // Immutable metadata belongs to this mount; no original file is consulted.
 const ChunkEntry* Find(const std::filesystem::path& host)const;
 std::vector<ChunkEntry> List(const std::filesystem::path& host)const;
 ChunkMount(const ChunkMount&)=delete;ChunkMount& operator=(const ChunkMount&)=delete;
 ChunkMount(ChunkMount&&)=default;ChunkMount& operator=(ChunkMount&&)=default;
 std::unique_ptr<ChunkFile> TryOpen(const std::filesystem::path& host)const;
 const std::filesystem::path& SourceRoot()const noexcept{return source_;}
 ChunkStats Stats()const{return store_->Stats();}
 size_t Files()const noexcept{return files_;}
};
}
