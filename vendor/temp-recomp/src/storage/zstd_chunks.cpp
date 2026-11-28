#include "zstd_chunks.h"
#define ZSTD_STATIC_LINKING_ONLY
#include "zstd.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>
namespace temp_recomp::storage {
namespace {
constexpr uint32_t kMinChunk=64u<<10,kMaxChunk=4u<<20;
std::atomic<uint64_t> next_id{1};
uint32_t U32(const uint8_t* p){uint32_t n=0;for(unsigned i=0;i<4;++i)n|=uint32_t(p[i])<<(8*i);return n;}
uint64_t U64(const uint8_t* p){uint64_t n=0;for(unsigned i=0;i<8;++i)n|=uint64_t(p[i])<<(8*i);return n;}
void Seek(FILE* f,uint64_t offset){
 if(offset>uint64_t(std::numeric_limits<int64_t>::max()))throw std::runtime_error("Chunk offset exceeds signed file range");
#ifdef _WIN32
 if(_fseeki64(f,int64_t(offset),SEEK_SET))
#else
 if(fseeko(f,off_t(offset),SEEK_SET))
#endif
 throw std::runtime_error("Chunk seek failed");
}
FILE* OpenFile(const std::filesystem::path& path){
#ifdef _WIN32
 return _wfopen(path.c_str(),L"rb");
#else
 return std::fopen(path.c_str(),"rb");
#endif
}
void ReadExact(FILE* f,void* out,size_t n){if(std::fread(out,1,n,f)!=n)throw std::runtime_error("Truncated chunk pack");}
void Check(size_t status){if(ZSTD_isError(status))throw std::runtime_error(ZSTD_getErrorName(status));}
bool ValidChunk(size_t n){return n>=kMinChunk&&n<=kMaxChunk&&(n&(n-1))==0;}
void Decode(ZSTD_DCtx* decoder,uint8_t* out,size_t want,const uint8_t* in,size_t size,uint32_t chunk){
 ZSTD_frameHeader h{};size_t status=ZSTD_getFrameHeader(&h,in,size);Check(status);
 if(status||h.frameType!=ZSTD_frame||!h.checksumFlag||h.dictID||h.frameContentSize!=want||h.windowSize>chunk)throw std::runtime_error("Invalid independent checksummed chunk frame");
 size_t decoded=ZSTD_decompressDCtx(decoder,out,want,in,size);Check(decoded);
 if(decoded!=want)throw std::runtime_error("Chunk decode length differs");
}
}
struct ChunkFile::Impl {
 FILE* fp=nullptr;std::filesystem::path path;uint64_t size=0,file_bytes=0,id=0,position=UINT64_MAX,last_end=UINT64_MAX,generation=0;
 uint32_t chunk=0,count=0;bool closed=false;uint64_t offset_first=0;size_t offset_count=0;
 std::array<uint8_t,33*8> offsets{};std::chrono::steady_clock::time_point last_return{};
 ~Impl(){if(fp)std::fclose(fp);}
};
struct ChunkStore::Impl {
 struct Slot {uint64_t file=0,index=0,age=0;size_t bytes=0,capacity=0;bool ahead=false;std::unique_ptr<uint8_t[]> data;};
 struct Task {std::shared_ptr<ChunkFile::Impl> file;uint64_t index=0,begin=0,end=0,generation=0;bool offsets=false;};
 mutable std::mutex lock;std::condition_variable wake;std::array<Slot,64> slots;std::vector<uint8_t> compressed,ahead_compressed;
 std::unique_ptr<uint8_t[]> ahead_output;ZSTD_DCtx* decoder=nullptr;ZSTD_DCtx* ahead_decoder=nullptr;
 size_t budget,max_chunk,used=0,reserved=0;uint64_t age=0;bool timings,stop=false;ChunkOptions options;ChunkStats stats;
 std::optional<Task> pending;uint64_t busy_file=0,busy_index=0,ahead_estimate_ns=100000;std::thread worker;
 Impl(size_t b,size_t m,bool t,ChunkOptions o):budget(b),max_chunk(m),timings(t),options(o){
  if(!ValidChunk(m)||b<m||b>64u<<20)throw std::invalid_argument("Invalid chunk cache budget");
  compressed.resize(ZSTD_COMPRESSBOUND(m));decoder=ZSTD_createDCtx();if(!decoder)throw std::bad_alloc();
  try{if(options.read_ahead){ahead_compressed.resize(compressed.size());ahead_output.reset(new uint8_t[m]);ahead_decoder=ZSTD_createDCtx();if(!ahead_decoder)throw std::bad_alloc();stats.ahead_decoder_bytes=ZSTD_sizeof_DCtx(ahead_decoder);worker=std::thread([this]{Run();});}}
  catch(...){ZSTD_freeDCtx(ahead_decoder);ZSTD_freeDCtx(decoder);throw;}
 }
 ~Impl(){ {std::lock_guard guard(lock);stop=true;pending.reset();}wake.notify_one();if(worker.joinable())worker.join();ZSTD_freeDCtx(ahead_decoder);ZSTD_freeDCtx(decoder);}
 Slot* Find(uint64_t file,uint64_t index){for(auto& s:slots)if(s.file==file&&s.bytes&&s.index==index)return &s;return nullptr;}
 void Evict(Slot& s){used-=s.bytes;s.bytes=0;s.file=0;s.ahead=false;
  if(!options.reuse_buffers){reserved-=s.capacity;s.capacity=0;s.data.reset();}
 }
 Slot& Acquire(size_t want){
  while(used+want>budget){auto victim=std::min_element(slots.begin(),slots.end(),[](const Slot&a,const Slot&b){return (a.bytes?a.age:UINT64_MAX)<(b.bytes?b.age:UINT64_MAX);});if(!victim->bytes)throw std::logic_error("Chunk cache accounting differs");Evict(*victim);}
  Slot* at=nullptr;
  for(auto& s:slots)if(!s.bytes&&s.capacity>=want){at=&s;break;}
  if(!at){size_t capacity=options.reuse_buffers?max_chunk:want;
   if(reserved+capacity<=budget)for(auto& s:slots)if(!s.bytes&&!s.data){at=&s;break;}
   if(!at){at=&*std::min_element(slots.begin(),slots.end(),[](const Slot&a,const Slot&b){return (a.bytes?a.age:UINT64_MAX)<(b.bytes?b.age:UINT64_MAX);});if(!at->bytes)throw std::logic_error("No chunk cache victim");Evict(*at);}
   if(at->capacity<want){reserved-=at->capacity;at->data.reset(options.reuse_buffers?new uint8_t[capacity]:new uint8_t[capacity]());at->capacity=capacity;reserved+=capacity;++stats.allocations;}
  }
  if(at->bytes)Evict(*at);return *at;
 }
 void Publish(Slot& slot,ChunkFile::Impl& file,uint64_t index,size_t want,bool ahead){slot.file=file.id;slot.index=index;slot.age=++age;slot.bytes=want;slot.ahead=ahead;used+=want;}
 void Position(ChunkFile::Impl& f,uint64_t at){if(!options.cache_offsets||f.position!=at){Seek(f.fp,at);++stats.seeks;f.position=at;}}
 void Read(ChunkFile::Impl& f,void* out,size_t bytes){ReadExact(f.fp,out,bytes);f.position+=bytes;}
 void Bounds(const ChunkFile::Impl& f,uint64_t begin,uint64_t end){uint64_t first=24+(uint64_t(f.count)+1)*8;if(begin<first||end<=begin||end>f.file_bytes||end-begin>compressed.size())throw std::runtime_error("Invalid chunk offset table");}
 bool CachedOffsets(const ChunkFile::Impl& f,uint64_t index,uint64_t& begin,uint64_t& end){if(!options.cache_offsets||index<f.offset_first||index+1>=f.offset_first+f.offset_count)return false;size_t at=size_t(index-f.offset_first)*8;begin=U64(f.offsets.data()+at);end=U64(f.offsets.data()+at+8);return true;}
 void Offsets(ChunkFile::Impl& f,uint64_t index,uint64_t& begin,uint64_t& end){
  if(CachedOffsets(f,index,begin,end))return;
  f.offset_first=options.cache_offsets?(index/32)*32:index;f.offset_count=std::min<uint64_t>(options.cache_offsets?33:2,uint64_t(f.count)+1-f.offset_first);
  Position(f,24+f.offset_first*8);Read(f,f.offsets.data(),f.offset_count*8);++stats.index_reads;
  size_t at=size_t(index-f.offset_first)*8;begin=U64(f.offsets.data()+at);end=U64(f.offsets.data()+at+8);
 }
 Slot& Load(ChunkFile::Impl& f,uint64_t index){
  if(auto* s=Find(f.id,index)){s->age=++age;++stats.hits;if(s->ahead){++stats.ahead_used;s->ahead=false;}return *s;}
  size_t want=size_t(std::min<uint64_t>(f.chunk,f.size-index*f.chunk));uint64_t begin,end;Offsets(f,index,begin,end);Bounds(f,begin,end);
  Position(f,begin);Read(f,compressed.data(),size_t(end-begin));auto& slot=Acquire(want);
  Decode(decoder,slot.data.get(),want,compressed.data(),size_t(end-begin),f.chunk);Publish(slot,f,index,want,false);
  ++stats.decoded;stats.compressed_bytes+=end-begin;stats.decoded_bytes+=want;return slot;
 }
 void Schedule(const std::shared_ptr<ChunkFile::Impl>& f,uint64_t end,uint64_t gap_ns){
  if(!options.read_ahead||!end)return;uint64_t index=(end-1)/f->chunk+1;
  if(index>=f->count||Find(f->id,index)||(busy_file==f->id&&busy_index==index)||(pending&&pending->file->id==f->id&&pending->index==index))return;
  if(gap_ns<ahead_estimate_ns){++stats.ahead_throttled;return;}
  Task task{f,index};task.generation=f->generation;task.offsets=CachedOffsets(*f,index,task.begin,task.end);pending=std::move(task);++stats.ahead_scheduled;wake.notify_one();
 }
 bool Stale(const Task& task){return stop||task.file->closed||task.file->generation!=task.generation||task.file->last_end>task.index*task.file->chunk||Find(task.file->id,task.index);}
 void Run(){
  for(;;){Task task;{std::unique_lock guard(lock);wake.wait(guard,[&]{return stop||pending.has_value();});if(stop)return;task=std::move(*pending);pending.reset();busy_file=task.file->id;busy_index=task.index;}
   {std::lock_guard guard(lock);if(Stale(task)){++stats.ahead_cancelled;busy_file=0;continue;}}
   auto work_start=std::chrono::steady_clock::now();bool valid=false,cancelled=false;size_t want=size_t(std::min<uint64_t>(task.file->chunk,task.file->size-task.index*task.file->chunk));uint64_t index_reads=0,seeks=0;
   try{std::unique_ptr<FILE,decltype(&std::fclose)> file(OpenFile(task.file->path),&std::fclose);if(!file)throw std::runtime_error("Cannot open read-ahead pack");
    if(!task.offsets){uint8_t pair[16];Seek(file.get(),24+task.index*8);++seeks;ReadExact(file.get(),pair,16);task.begin=U64(pair);task.end=U64(pair+8);++index_reads;}
    Bounds(*task.file,task.begin,task.end);Seek(file.get(),task.begin);++seeks;ReadExact(file.get(),ahead_compressed.data(),size_t(task.end-task.begin));
    {std::lock_guard guard(lock);cancelled=Stale(task);}
    if(!cancelled){Decode(ahead_decoder,ahead_output.get(),want,ahead_compressed.data(),size_t(task.end-task.begin),task.file->chunk);valid=true;}
   }catch(...){valid=false;}
   {std::lock_guard guard(lock);stats.ahead_decoder_bytes=ZSTD_sizeof_DCtx(ahead_decoder);stats.seeks+=seeks;stats.index_reads+=index_reads;
    if(valid){auto ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-work_start).count());ahead_estimate_ns=std::clamp<uint64_t>((ahead_estimate_ns*3+ns)/4,25000,2000000);++stats.ahead_decoded;stats.compressed_bytes+=task.end-task.begin;stats.decoded_bytes+=want;
     if(!Stale(task)){
      try{auto& slot=Acquire(want);std::memcpy(slot.data.get(),ahead_output.get(),want);Publish(slot,*task.file,task.index,want,true);++stats.ahead_ready;}catch(...){++stats.ahead_errors;}
     }else ++stats.ahead_discarded;
    }else if(cancelled)++stats.ahead_cancelled;else ++stats.ahead_errors;
    busy_file=0;
   }
  }
 }
};
ChunkFile::ChunkFile(std::shared_ptr<Impl> p,std::shared_ptr<ChunkStore> s):impl_(std::move(p)),store_(std::move(s)){}
ChunkFile::~ChunkFile(){store_->Forget(*this);}
uint64_t ChunkFile::Size()const noexcept{return impl_->size;}
uint32_t ChunkFile::ChunkBytes()const noexcept{return impl_->chunk;}
size_t ChunkFile::Read(uint64_t offset,void* out,size_t bytes){return store_->Read(*this,offset,out,bytes);}
ChunkStore::ChunkStore(size_t b,size_t m,bool t,ChunkOptions o):impl_(std::make_unique<Impl>(b,m,t,o)){}
std::shared_ptr<ChunkStore> ChunkStore::Create(size_t b,size_t m,bool t,ChunkOptions o){return std::shared_ptr<ChunkStore>(new ChunkStore(b,m,t,o));}
ChunkStore::~ChunkStore()=default;
std::unique_ptr<ChunkFile> ChunkStore::Open(const std::filesystem::path& path){
 auto p=std::make_shared<ChunkFile::Impl>();p->path=std::filesystem::absolute(path);p->fp=OpenFile(p->path);if(!p->fp)throw std::runtime_error("Cannot open chunk pack");
 std::error_code error;p->file_bytes=std::filesystem::file_size(path,error);if(error||p->file_bytes<32)throw std::runtime_error("Invalid chunk pack size");
 uint8_t h[24];ReadExact(p->fp,h,24);if(std::memcmp(h,"TCZSTD01",8))throw std::runtime_error("Unknown chunk pack version");
 p->size=U64(h+8);p->chunk=U32(h+16);p->count=U32(h+20);
 if(!ValidChunk(p->chunk)||p->chunk>impl_->max_chunk||p->size/p->chunk+bool(p->size%p->chunk)!=p->count)throw std::runtime_error("Invalid chunk dimensions");
 uint64_t first=24+(uint64_t(p->count)+1)*8;if(first>p->file_bytes)throw std::runtime_error("Truncated chunk table");
 uint8_t pair[8];ReadExact(p->fp,pair,8);if(U64(pair)!=first)throw std::runtime_error("Invalid first chunk offset");
 Seek(p->fp,24+uint64_t(p->count)*8);ReadExact(p->fp,pair,8);if(U64(pair)!=p->file_bytes)throw std::runtime_error("Invalid last chunk offset");
 p->id=next_id.fetch_add(1);if(!p->id)throw std::runtime_error("Chunk handle identity exhausted");return std::unique_ptr<ChunkFile>(new ChunkFile(std::move(p),shared_from_this()));
}
size_t ChunkStore::Read(ChunkFile& file,uint64_t offset,void* destination,size_t bytes){
 using Clock=std::chrono::steady_clock;auto start=(impl_->timings||impl_->options.read_ahead)?Clock::now():Clock::time_point{};std::lock_guard guard(impl_->lock);auto& s=*impl_;++s.stats.reads;
 auto finish=[&]{if(s.timings){uint64_t ns=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();s.stats.read_ns+=ns;s.stats.max_read_ns=std::max(s.stats.max_read_ns,ns);s.stats.over_1ms+=ns>1000000;s.stats.over_4ms+=ns>4000000;s.stats.over_16ms+=ns>16000000;}};
 try{
  if(!bytes||offset>=file.Size()){finish();return 0;}if(!destination)throw std::invalid_argument("Null chunk read destination");
  bytes=size_t(std::min<uint64_t>(bytes,file.Size()-offset));auto* out=static_cast<uint8_t*>(destination);size_t done=0;
  while(done<bytes){uint64_t at=offset+done,index=at/file.ChunkBytes();size_t within=size_t(at%file.ChunkBytes());auto& slot=s.Load(*file.impl_,index);size_t n=std::min(bytes-done,slot.bytes-within);std::memcpy(out+done,slot.data.get()+within,n);done+=n;}
  bool sequential=offset==file.impl_->last_end;if(!sequential)++file.impl_->generation;file.impl_->last_end=offset+done;if(sequential&&s.options.read_ahead){auto gap=std::chrono::duration_cast<std::chrono::nanoseconds>(start-file.impl_->last_return).count();s.Schedule(file.impl_,offset+done,uint64_t(std::max<int64_t>(0,gap)));}if(s.options.read_ahead)file.impl_->last_return=Clock::now();
  s.stats.requested_bytes+=done;finish();return done;
 }catch(...){file.impl_->last_end=UINT64_MAX;file.impl_->position=UINT64_MAX;file.impl_->offset_count=0;++file.impl_->generation;++s.stats.errors;finish();throw;}
}
void ChunkStore::Forget(ChunkFile& file){std::lock_guard guard(impl_->lock);file.impl_->closed=true;if(impl_->pending&&impl_->pending->file->id==file.impl_->id)impl_->pending.reset();for(auto& slot:impl_->slots)if(slot.file==file.impl_->id&&slot.bytes)impl_->Evict(slot);}
ChunkStats ChunkStore::Stats()const{std::lock_guard guard(impl_->lock);auto s=impl_->stats;s.cached_bytes=impl_->used;s.cache_reserved_bytes=impl_->reserved;s.ahead_pending=size_t(impl_->busy_file!=0)+size_t(impl_->pending.has_value());s.scratch_bytes=impl_->compressed.size();s.decoder_bytes=ZSTD_sizeof_DCtx(impl_->decoder);s.ahead_buffer_bytes=impl_->ahead_compressed.size()+(impl_->ahead_output?impl_->max_chunk:0);return s;}
} // namespace temp_recomp::storage
