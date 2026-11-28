// Producer-thread diagnostic only. Runtime addresses are observed, not invented.
#include "uniform_upload_trace.h"
#include "queue_timeline.h"
#include "immediate_trace.h"
#include <immintrin.h>
namespace d3d {
namespace {
using Upload=temp_recomp::UniformUploadCall;
static std::array<uint32_t,84>UploadCpu(const X86Context&c){
 std::array<uint32_t,84>out{};size_t n=0;
 for(auto value:{c.eax,c.ecx,c.edx,c.ebx,c.esp,c.ebp,c.esi,c.edi,c.cf,c.zf,c.sf,c.of,c.pf,c.df,c.xflags,c.fs_base,c.top,uint32_t(c.fcw),uint32_t(c.fsw),c.mxcsr})out[n++]=value;
 auto wide=[&](uint64_t value){out[n++]=uint32_t(value);out[n++]=uint32_t(value>>32);};
 for(const auto&value:c.st)wide(std::bit_cast<uint64_t>(value));for(auto value:c.mm)wide(value);for(const auto&x:c.xmm)for(auto value:x.u)out[n++]=value;
 if(n!=out.size())throw std::logic_error("Uniform CPU snapshot layout");return out;
}
static bool UploadReadable(uint32_t address,uint32_t bytes){
 if(!bytes)return true;if(!temp_recomp::InlineSpan(address,bytes))return false;
 const uint64_t end=uint64_t(address)+bytes;for(uint64_t page=address&~uint64_t(4095);page<end;page+=4096)if(!mem::IsCommitted(uint32_t(std::max<uint64_t>(page,address))))return false;return true;
}
class UploadCapture final:public temp_recomp::UniformCallCaptureSink<X86Context>,public temp_recomp::QueueCaptureSink {
 std::filesystem::path directory_;temp_recomp::UniformUploadTrace trace_;std::string error_;bool active_=false,finished_=false;unsigned calls_active_=0;
 temp_recomp::ImmediateTrace immediate_;temp_recomp::QueueTimeline queue_;std::vector<uint32_t>open_,upload_tokens_;std::vector<std::thread::id>threads_;
 using Event=temp_recomp::QueueTimelineEvent;using Reason=temp_recomp::QueueCaptureReason;
 uint32_t Thread(){auto id=std::this_thread::get_id();for(size_t i=0;i<threads_.size();++i)if(threads_[i]==id)return uint32_t(i+1);if(threads_.size()>=64)throw std::length_error("Queue capture thread limit");threads_.push_back(id);return uint32_t(threads_.size());}
 template<class T>static uint64_t BitsHash(const T&value){uint64_t h=1469598103934665603ull;const auto*p=reinterpret_cast<const uint8_t*>(&value);for(size_t i=0;i<sizeof(value);++i)h=(h^p[i])*1099511628211ull;return h;}
 std::array<uint32_t,Event::Fields>Snapshot(unsigned fp){std::array<uint32_t,Event::Fields>a{};a[Event::Read]=g_walk;a[Event::Push]=Dev(kDevPush);a[Event::Threshold]=Dev(kDevThreshold);a[Event::Scratch]=g_scratch_push;a[Event::ScratchBytes]=g_scratch_size;a[Event::Primitive]=g_im_prim;a[Event::Mask]=g_im_mask;if(g_im_vertices.size()>UINT32_MAX)throw std::length_error("Queue immediate vertex count");a[Event::VertexWords]=uint32_t(g_im_vertices.size());a[Event::Compact]=g_im_capture.Active();auto bank=BitsHash(g_state.vsc),attrs=BitsHash(g_im_attr);a[Event::VscHashLow]=uint32_t(bank);a[Event::VscHashHigh]=uint32_t(bank>>32);a[Event::AttrHashLow]=uint32_t(attrs);a[Event::AttrHashHigh]=uint32_t(attrs>>32);a[Event::Mxcsr]=fp;return a;}
 void OwnImmediate(const Event&e){if(e.reason!=Reason::Frame&&e.reason!=Reason::Walk&&e.reason!=Reason::ImmediateBegin&&e.reason!=Reason::ImmediateEnd)return;if(g_im_capture.Planned())throw std::runtime_error("Immediate replay does not support compact/planned capture");temp_recomp::ImmediateSnapshot s;s.event=uint32_t(queue_.events.size());s.primitive=g_im_prim;s.mask=g_im_mask;s.mxcsr=e.state[Event::Mxcsr];std::memcpy(s.attributes.data(),g_im_attr,sizeof(g_im_attr));s.vertices.resize(g_im_vertices.size());if(!s.vertices.empty())std::memcpy(s.vertices.data(),g_im_vertices.data(),s.vertices.size()*4);immediate_.Add(std::move(s));}
 uint32_t Open(Reason reason,uint32_t argument,uint32_t upload,unsigned fp){Event e;e.reason=reason;e.token=uint32_t(queue_.events.size()+1);e.parent=open_.empty()?0:open_.back();e.upload=upload;e.argument=argument;e.thread=Thread();e.state=Snapshot(fp);
  if(reason==Reason::Walk){const uint64_t begin=g_walk,end=argument,base=g_scratch_push,bytes=g_scratch_size;if(begin&&begin<=end&&begin>=base&&end<=base+bytes&&!((begin|end)&3)&&end-begin<=0x200000&&UploadReadable(uint32_t(begin),uint32_t(end-begin))){e.payload=1;e.words.reserve(size_t(end-begin)/4);for(uint64_t p=begin;p<end;p+=4)e.words.push_back(R32(uint32_t(p)));}}
  const auto token=e.token;queue_.Add(std::move(e));OwnImmediate(queue_.events.back());open_.push_back(token);return token;
 }
 void Close(uint32_t token,bool completed,unsigned fp,uint32_t frame=0){if(open_.empty()||open_.back()!=token)throw std::runtime_error("Queue capture nesting differs");const auto&begin=queue_.events.at(token-1);Event e;e.reason=begin.reason;e.end=1;e.token=token;e.parent=begin.parent;e.upload=begin.upload;e.argument=e.reason==Reason::Frame?frame:begin.argument;e.completed=completed?1:0;e.thread=Thread();e.state=Snapshot(fp);queue_.Add(std::move(e));OwnImmediate(queue_.events.back());open_.pop_back();if(!completed)Fail("Queue operation threw before completion");}

 void Fail(const char*reason)noexcept{if(error_.empty())try{error_=reason;}catch(...){}}
public:
 explicit UploadCapture(std::filesystem::path directory):directory_(std::filesystem::absolute(std::move(directory))){if(!std::filesystem::is_directory(directory_)||!std::filesystem::is_empty(directory_))throw std::invalid_argument("Uniform capture requires an existing empty directory");}
 uint64_t Begin(const X86Context&ctx,uint8_t*base)noexcept override{
  g_lock.lock();const unsigned saved=_mm_getcsr();
  try{
   if(!active_||!error_.empty()){g_lock.unlock();return 0;}
   if(calls_active_||base!=mem::Base()||!g_backend||gpu::g_extension||!UploadReadable(ctx.esp,12))throw std::runtime_error("Uniform capture nested/context/stack unsupported");
   Upload call;auto&m=call.meta;call.before=UploadCpu(ctx);m[Upload::Caller]=R32(ctx.esp);m[Upload::First]=R32(ctx.esp+4)+96u;m[Upload::Words]=ctx.eax;m[Upload::Source]=R32(ctx.esp+8);m[Upload::Stack]=ctx.esp;
   m[Upload::Cursor]=Dev(kDevPush);m[Upload::Threshold]=Dev(kDevThreshold);m[Upload::ReadCursor]=g_walk;m[Upload::Scratch]=g_scratch_push;m[Upload::ScratchBytes]=g_scratch_size;m[Upload::Device]=kDevice;m[Upload::DeviceBytes]=XDK_CDevice_Size;
   m[Upload::SourcePhysical]=mem::PhysicalFromVirtualInline(m[Upload::Source]);m[Upload::StackPhysical]=mem::PhysicalFromVirtualInline(ctx.esp);m[Upload::DevicePhysical]=mem::PhysicalFromVirtualInline(kDevice);m[Upload::ScratchPhysical]=mem::PhysicalFromVirtualInline(g_scratch_push);m[Upload::MxcsrBefore]=saved;m[Upload::CentreShift]=std::bit_cast<uint32_t>(FrameCentreShift());
   if(ctx.eax>temp_recomp::UniformUploadTrace::MaxWords)throw std::length_error("Uniform capture source count limit");
   call.values.reserve(ctx.eax);for(uint32_t i=0;i<ctx.eax;++i){const uint64_t offset=uint64_t(i)*4;const uint32_t source=m[Upload::Source];if((ctx.df&&offset>source)||(!ctx.df&&uint64_t(source)+offset>UINT32_MAX))throw std::runtime_error("Uniform capture source wraps");const uint32_t at=ctx.df?source-uint32_t(offset):source+uint32_t(offset);if(!UploadReadable(at,4))throw std::runtime_error("Uniform capture source unreadable");call.values.push_back(R32(at));}
   m[Upload::ImmediatePrimitive]=g_im_prim;m[Upload::ImmediateMask]=g_im_mask;
   const uint32_t begin=m[Upload::ReadCursor],end=m[Upload::Cursor];
   if(g_im_capture.Active()||begin>end||((begin|end)&3)||uint64_t(end)-begin>0x200000||!UploadReadable(begin,end-begin))throw std::runtime_error("Uniform capture pending-prefix span unsupported");
   call.prefix.reserve((end-begin)/4);for(uint32_t at=begin;at<end;at+=4)call.prefix.push_back(R32(at));
   trace_.Add(std::move(call));upload_tokens_.push_back(Open(Reason::Upload,uint32_t(trace_.calls.size()),uint32_t(trace_.calls.size()),saved));++calls_active_;_mm_setcsr(saved);return trace_.calls.size();
  }catch(const std::exception&e){Fail(e.what());}catch(...){Fail("Unknown uniform capture failure");}
  _mm_setcsr(saved);g_lock.unlock();return 0;
 }
 void End(uint64_t token,const X86Context&ctx,bool completed)noexcept override{
  const unsigned saved=_mm_getcsr();try{
   if(!calls_active_||token!=trace_.calls.size())throw std::runtime_error("Uniform capture call order differs");auto&call=trace_.calls.at(size_t(token-1));call.after=UploadCpu(ctx);call.meta[Upload::MxcsrAfter]=saved;call.meta[Upload::AfterCursor]=Dev(kDevPush);call.meta[Upload::AfterReadCursor]=g_walk;call.meta[Upload::Completed]=completed?1:0;if(!completed)Fail("Observed upload threw before completion");Close(upload_tokens_.at(size_t(token-1)),completed,saved);
  }catch(const std::exception&e){Fail(e.what());}catch(...){Fail("Unknown uniform capture completion failure");}
  if(calls_active_)--calls_active_;_mm_setcsr(saved);g_lock.unlock();
 }
 uint64_t BeginQueue(Reason reason,uint32_t argument)noexcept override{g_lock.lock();const unsigned saved=_mm_getcsr();try{if(!active_||!error_.empty()){g_lock.unlock();return 0;}if(reason==Reason::Walk&&argument==g_walk){++queue_.idle_walks;g_lock.unlock();return 0;}const auto token=Open(reason,argument,calls_active_?uint32_t(trace_.calls.size()):0,saved);_mm_setcsr(saved);return token;}catch(const std::exception&e){Fail(e.what());}catch(...){Fail("Unknown queue begin failure");}_mm_setcsr(saved);g_lock.unlock();return 0;}
 void EndQueue(uint64_t token,bool completed)noexcept override{const unsigned saved=_mm_getcsr();try{Close(uint32_t(token),completed,saved);}catch(const std::exception&e){Fail(e.what());}catch(...){Fail("Unknown queue end failure");}_mm_setcsr(saved);g_lock.unlock();}
 void Poll(uint32_t frame){
  if(finished_)return;
  if(active_){
   temp_recomp::queue_capture_sink.store(nullptr,std::memory_order_release);
   temp_recomp::uniform_call_capture_sink<X86Context>.store(nullptr,std::memory_order_release);active_=false;finished_=true;trace_.end_frame=frame;std::memcpy(trace_.final.data(),g_state.vsc.data(),sizeof(trace_.final));
   try{if(calls_active_||frame!=trace_.begin_frame+1)throw std::runtime_error("Uniform capture frame/call boundary differs");if(error_.empty()){queue_.end_frame=frame;queue_.upload_count=uint32_t(trace_.calls.size());Close(1,true,_mm_getcsr(),frame);queue_.Validate();immediate_.ValidateLinked(queue_);trace_.Save(directory_/"calls.truniform");queue_.Save(directory_/"queue.trqueue");immediate_.Save(directory_/"immediate.trvertex");}}catch(const std::exception&e){Fail(e.what());}
   std::ofstream out(directory_/"result.json",std::ios::binary);out<<"{\"schema\":1,\"complete\":"<<(error_.empty()?"true":"false")<<",\"begin_frame\":"<<trace_.begin_frame<<",\"end_frame\":"<<trace_.end_frame<<",\"calls\":"<<trace_.calls.size()<<",\"source_words\":";uint64_t words=0;for(const auto&call:trace_.calls)words+=call.values.size();out<<words<<",\"queue_events\":"<<queue_.events.size()<<",\"idle_walks\":"<<queue_.idle_walks<<",\"queue_file\":\"queue.trqueue\",\"immediate_file\":\"immediate.trvertex\",\"retained_payload_bytes\":"<<trace_.Bytes()<<",\"scope\":\"Original recognized vertex-constant writer CPU inputs and outputs for one producer frame; not all graphics or game execution.\",\"error\":\"";for(unsigned char c:error_){if(c=='"'||c=='\\')out<<'\\';if(c>=32)out<<c;}out<<"\"}\n";out.close();if(!out)throw std::runtime_error("Uniform capture result write failed");LOGR("uniform upload capture: %s,calls %llu%s%s",error_.empty()?"saved":"failed",(unsigned long long)trace_.calls.size(),error_.empty()?"":": ",error_.c_str());return;
  }
  if(!std::filesystem::exists(directory_/"capture.request"))return;
  // Compiler-selected bypasses do not enter the original writer. Reject them
  // explicitly instead of claiming this stream covers calls we never observed.
  if(d3d::NativeStackSourceEnabled()||d3d::NativePreparationsEnabled()||d3d::NativeStackUniformDirect24Enabled()||temp_recomp::UniformRecordsEnabled()||temp_recomp::StackUniformsEnabled()||temp_recomp::RuntimeInlineConstantControl().Current()!=temp_recomp::InlineConstantPolicy::Reference)throw std::invalid_argument("Upload capture currently requires the original uniform writer policy");
  trace_.begin_frame=frame;std::memcpy(trace_.initial.data(),g_state.vsc.data(),sizeof(trace_.initial));active_=true;queue_.begin_frame=frame;Open(Reason::Frame,frame,0,_mm_getcsr());temp_recomp::queue_capture_sink.store(this,std::memory_order_release);temp_recomp::uniform_call_capture_sink<X86Context>.store(this,std::memory_order_release);std::ofstream out(directory_/"started.json",std::ios::binary);out<<"{\"recording\":true,\"producer_frame\":"<<frame<<"}\n";
 }
};
static std::unique_ptr<UploadCapture>g_upload_capture;
} // namespace
void ConfigureUniformCallCapture(){const char*path=std::getenv("TEMP_RECOMP_UNIFORM_RECORD_DIR");if(!path||!*path)return;if(g_upload_capture)throw std::logic_error("Uniform recording already configured");g_upload_capture=std::make_unique<UploadCapture>(path);}
void PollUniformCallCapture(uint32_t frame){if(g_upload_capture)g_upload_capture->Poll(frame);}
} // namespace d3d
