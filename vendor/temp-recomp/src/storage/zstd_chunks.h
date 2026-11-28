// Independent, checksummed Zstd frames with a bounded shared read cache.
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
namespace temp_recomp::storage {
struct ChunkOptions { bool reuse_buffers=true,cache_offsets=true,read_ahead=false; };
struct ChunkStats {
    uint64_t reads=0,hits=0,decoded=0,compressed_bytes=0,decoded_bytes=0,requested_bytes=0;
    uint64_t read_ns=0,max_read_ns=0,over_1ms=0,over_4ms=0,over_16ms=0,errors=0;
    uint64_t allocations=0,index_reads=0,seeks=0,ahead_scheduled=0,ahead_decoded=0,ahead_ready=0,ahead_used=0,ahead_discarded=0,ahead_errors=0,ahead_cancelled=0,ahead_throttled=0;
    size_t cached_bytes=0,cache_reserved_bytes=0,scratch_bytes=0,decoder_bytes=0,ahead_buffer_bytes=0,ahead_decoder_bytes=0,ahead_pending=0;
};
class ChunkStore;
class ChunkFile final {
public:
    ~ChunkFile();
    ChunkFile(const ChunkFile&)=delete;ChunkFile& operator=(const ChunkFile&)=delete;
    uint64_t Size()const noexcept;
    uint32_t ChunkBytes()const noexcept;
    // Short reads at EOF; malformed frames/indices and I/O failures throw.
    // A failure after an earlier chunk may leave that earlier portion copied.
    size_t Read(uint64_t offset,void* destination,size_t bytes);
private:
    friend class ChunkStore;
    struct Impl;std::shared_ptr<Impl> impl_;std::shared_ptr<ChunkStore> store_;
    ChunkFile(std::shared_ptr<Impl>,std::shared_ptr<ChunkStore>);
};
class ChunkStore final:public std::enable_shared_from_this<ChunkStore> {
public:
    static std::shared_ptr<ChunkStore> Create(size_t cache_bytes=4u<<20,size_t max_chunk=64u<<10,bool timings=false,ChunkOptions options={});
    ~ChunkStore();
    std::unique_ptr<ChunkFile> Open(const std::filesystem::path& path);
    ChunkStats Stats()const;
private:
    friend class ChunkFile;
    struct Impl;std::unique_ptr<Impl> impl_;
    ChunkStore(size_t,size_t,bool,ChunkOptions);
    size_t Read(ChunkFile&,uint64_t,void*,size_t);
    void Forget(ChunkFile&);
};
} // namespace temp_recomp::storage
