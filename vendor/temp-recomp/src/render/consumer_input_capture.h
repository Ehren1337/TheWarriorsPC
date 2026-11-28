/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Carried forward from the project's bundled runtime/gpu/consumer_input_capture.h.
// Developer-only consumer observations. Included only by capture-enabled sources.
#pragma once
#include "producer_input_capture.h"
#include <exception>
#include <atomic>
#include <set>
#include "native_completion.h"
namespace temp_recomp {
struct ConsumerInputClock{static constexpr uint32_t ExecutingCompletion=0x80000000u;std::atomic<uint64_t>value{0};void PublishCompletion(uint32_t session,uint32_t sequence)noexcept{value.store((uint64_t(session)<<32)|(sequence|ExecutingCompletion),std::memory_order_release);}void Publish(uint32_t session,uint32_t sequence)noexcept{value.store((uint64_t(session)<<32)|sequence,std::memory_order_release);}};
inline std::atomic<uint32_t>consumer_input_session_counter{1};
// All writes belong to the render thread. Producer never accesses this sink.
class ConsumerInputTrace {
 using Writer=archive_detail::Writer;
 std::filesystem::path root_;std::ofstream file_;size_t used_=0,limit_;
 struct ResourceOwner{uint32_t id;std::shared_ptr<const void>owner;};
 std::unordered_map<const void*,ResourceOwner>resources_;uint64_t retained_resource_bytes_=0;
 struct SnapshotRequest{uint32_t ticket,id,sub,role,pitch,rows,slices,row_bytes;bool fulfilled=false;};
 std::vector<SnapshotRequest>snapshot_requests_;
 std::set<std::array<uint32_t,3>>captured_levels_;
 std::set<std::array<uint32_t,2>>snapshot_subresources_;
 std::set<std::array<uint32_t,4>>snapshot_points_;std::set<uint32_t>destination_resources_;
 struct CompletionSinkIdentityEntry{std::weak_ptr<CompletionSink>owner;const CompletionSink*address;};
 std::vector<CompletionSinkIdentityEntry>completion_sinks_;
 struct ReadbackDestination{uint32_t identity,generation,pitch,capacity;const void*address;};std::vector<ReadbackDestination>readback_destinations_;
 uint32_t session_identity_=consumer_input_session_counter.fetch_add(1);
 uint32_t draws_=0,events_=0,operations_=0,active_opcode_=UINT32_MAX;bool session_=false;bool active_=false,finished_=false,owns_lock_=false;
 bool ResourceTicket(uint32_t ticket)const noexcept{return ticket==draws_||(session_&&active_opcode_==11&&ticket==(0x80000000u|operations_));}
 void Unlock()noexcept{if(owns_lock_){std::error_code ec;std::filesystem::remove(root_/"consumer-inputs.lock",ec);owns_lock_=false;}}
 void Raw(std::span<const uint8_t>v){if(v.empty())return;file_.write(reinterpret_cast<const char*>(v.data()),std::streamsize(v.size()));if(!file_)throw std::runtime_error("Consumer trace write failed");used_+=v.size();}
 void Open(){
  if(active_||finished_)return;
  if(!std::filesystem::create_directory(root_/"consumer-inputs.lock"))throw std::runtime_error("Consumer trace already owned");owns_lock_=true;
  if(std::filesystem::exists(root_/"consumer-inputs.bin")||std::filesystem::exists(root_/"consumer-inputs.partial"))throw std::runtime_error("Consumer trace exists");
  file_.open(root_/"consumer-inputs.partial",std::ios::binary|std::ios::out);if(!file_)throw std::runtime_error("Cannot open consumer trace");active_=true;
  Writer w(32);const uint8_t magic[]{'T','R','C','O','N','S','0','1'};w.Raw(magic);w(uint32_t(15),uint32_t(0),uint64_t(limit_),uint64_t(session_identity_));Raw(w.bytes);
 }
 void Event(uint32_t type,uint32_t ticket,std::array<uint32_t,4>args,std::span<const uint8_t>payload){
  if(!active_)return;
  if(payload.size()>limit_||events_>=1000000||32u+uint64_t(payload.size())+32u>limit_-std::min(limit_,used_)){Finish(1);return;}
  Writer w(32);w(type,ticket,args,uint64_t(payload.size()));Raw(w.bytes);Raw(payload);++events_;
 }
public:
 static constexpr size_t MaxBytes=64u*1024*1024;
 explicit ConsumerInputTrace(std::filesystem::path root,size_t limit=MaxBytes):root_(std::move(root)),limit_(limit){
  if(!root_.is_absolute()||!std::filesystem::is_directory(root_)||std::filesystem::is_symlink(root_)||limit<96||limit>MaxBytes)throw std::invalid_argument("Invalid consumer capture directory/budget");
 }
 uint32_t SessionIdentity()const noexcept{return session_identity_;}
 bool Active()const noexcept{return active_;}
 bool SessionActive()const noexcept{return active_&&session_;}
 void StartSession()noexcept{try{Open();session_=active_;}catch(...){Finish(2);finished_=true;Unlock();}}
 uint32_t BeginOperation(uint32_t opcode,uint32_t draw_ticket,std::span<const uint8_t>metadata)noexcept{
  try{if(!SessionActive())return 0;if(opcode>14||metadata.size()>65536)throw std::runtime_error("Invalid observed command");const uint32_t sequence=operations_+1;Event(14,draws_,{sequence,opcode,draw_ticket,0},metadata);if(active_){operations_=sequence;active_opcode_=opcode;}return active_?sequence:0;}catch(...){Finish(2);return 0;}
 }
 void EndOperation(uint32_t sequence,uint32_t opcode,bool success)noexcept{
  try{if(!active_||!sequence)return;if(sequence!=operations_||opcode>14)throw std::runtime_error("Observed command ordinal changed");Event(15,draws_,{sequence,opcode,uint32_t(success),0},{});active_opcode_=UINT32_MAX;if(!success)Finish(2);}catch(...){Finish(2);}
 }
 uint32_t CompletionSinkIdentity(const std::shared_ptr<CompletionSink>&sink)noexcept{
  try{if(!SessionActive()||!sink)return 0;for(size_t n=0;n<completion_sinks_.size();++n)if(completion_sinks_[n].address==sink.get()&&!completion_sinks_[n].owner.owner_before(sink)&&!sink.owner_before(completion_sinks_[n].owner))return uint32_t(n+1);if(completion_sinks_.size()>=4096){Finish(1);return 0;}completion_sinks_.push_back({sink,sink.get()});return uint32_t(completion_sinks_.size());}catch(...){Finish(2);return 0;}
 }
 void CompletionOutcome(uint32_t sequence,uint32_t sink,uint32_t status,bool accepted,uint32_t boundary,uint32_t acknowledgement)noexcept{
  try{if(!SessionActive()||!sequence)return;if(sequence!=operations_||active_opcode_!=13||!sink||sink>completion_sinks_.size()||status>3||boundary>1||acknowledgement>2)throw std::runtime_error("Invalid completion observation");Writer w(8);w(boundary,acknowledgement);Event(21,draws_,{sequence,sink,status,uint32_t(accepted)},w.bytes);}catch(...){Finish(2);}
 }
 void ReadbackOutcome(uint32_t sequence,uint32_t reason,uint32_t identity,uint32_t requested,uint32_t width,uint32_t height,uint32_t pitch,size_t capacity,uint32_t flags,const void*destination,std::span<const uint8_t>pixels={},uint32_t generation=0)noexcept{
  try{if(!SessionActive()||!sequence)return;if(sequence!=operations_||active_opcode_!=7||reason>5||flags&~3u||(generation&&!(flags&1))||capacity>MaxBytes)throw std::runtime_error("Invalid readback observation");if((reason==0&&pixels.size()!=uint64_t(width)*height*4)||(reason!=0&&!pixels.empty()))throw std::runtime_error("Readback pixel scope differs");
   if((reason==0||reason==2)&&(flags&1)&&destination){auto found=std::find_if(readback_destinations_.begin(),readback_destinations_.end(),[&](const auto&v){return v.identity==identity&&v.generation==generation;});if(found==readback_destinations_.end()){if(readback_destinations_.size()>=4096){Finish(1);return;}readback_destinations_.push_back({identity,generation,pitch,uint32_t(capacity),destination});flags|=4;}else if(found->address==destination&&found->pitch==pitch&&found->capacity==capacity)flags|=4;}
   const uint64_t bytes=24u+pixels.size();if(events_>=1000000||bytes>limit_||32u+bytes+32u>limit_-std::min(limit_,used_)){Finish(1);return;}Writer w(56);w(uint32_t(22),draws_,std::array<uint32_t,4>{sequence,reason,identity,requested},bytes,width,height,pitch,uint32_t(capacity),flags,generation);Raw(w.bytes);Raw(pixels);++events_;
  }catch(...){Finish(2);}
 }
 size_t RemainingPayloadBytes()const noexcept{const auto remaining=limit_-std::min(limit_,used_);return active_&&remaining>=64?remaining-64:0;}
 void OperationPayload(uint32_t sequence,uint32_t opcode,uint32_t kind,std::span<const uint8_t>payload)noexcept{
  try{if(!SessionActive()||!sequence)return;if(sequence!=operations_||opcode!=12||kind<1||kind>4||(kind>=3&&!payload.empty()))throw std::runtime_error("Invalid target operation payload");Event(16,draws_,{sequence,opcode,kind,0},payload);}catch(...){Finish(2);}
 }
 void GeometryPayload(uint32_t sequence,std::span<const uint8_t>payload)noexcept{
  try{if(!SessionActive()||!sequence)return;if(sequence!=operations_)throw std::runtime_error("Invalid geometry operation payload");Event(17,draws_,{sequence,11,1,0},payload);}catch(...){Finish(2);}
 }
 void GeometryOutcome(uint32_t sequence,uint32_t status,uint32_t reason,uint32_t calls,uint32_t indexed)noexcept{
  try{if(!SessionActive()||!sequence)return;if(sequence!=operations_)throw std::runtime_error("Invalid geometry outcome ordinal");Writer w(4);w(indexed);Event(18,draws_,{sequence,status,reason,calls},w.bytes);}catch(...){Finish(2);}
 }
 void StatePayload(uint32_t sequence,uint32_t opcode,std::span<const uint8_t>payload)noexcept{
  try{if(!SessionActive()||!sequence)return;if(sequence!=operations_||(opcode!=1&&opcode!=2&&opcode!=3&&opcode!=11))throw std::runtime_error("Invalid state input operation");Event(19,draws_,{sequence,opcode,1,0},payload);}catch(...){Finish(2);}
 }
 void CopiedGeometryLayout(uint32_t ticket,std::span<const uint8_t>payload)noexcept{
  try{if(!active_)return;if(!ResourceTicket(ticket)||payload.size()>1024)throw std::runtime_error("Copied geometry layout scope");Event(20,ticket,{1,0,0,0},payload);}catch(...){Finish(2);}
 }
 ~ConsumerInputTrace(){Finish(3);Unlock();}
 ConsumerInputTrace(const ConsumerInputTrace&)=delete;ConsumerInputTrace&operator=(const ConsumerInputTrace&)=delete;
 void Begin(uint32_t ticket,uint32_t kind,const gpu::State&s)noexcept{
  if(finished_)return;
  try{Open();if(ticket!=draws_+1||kind>4)throw std::runtime_error("Consumer producer ordinal mismatch");Writer w(65536);ProducerInputTrace::ObserveState(w,s);Event(1,ticket,{kind,0,0,0},w.bytes);if(active_)++draws_;}catch(...){Finish(2);finished_=true;Unlock();}
 }
 void Bytes(uint32_t ticket,uint32_t stage,std::array<uint32_t,3>args,std::span<const uint8_t>bytes)noexcept{
  try{if(active_){if(!ResourceTicket(ticket)||stage<1||stage>7)throw std::runtime_error("Invalid consumer byte event");Event(2,ticket,{stage,args[0],args[1],args[2]},bytes);}}catch(...){Finish(2);}
 }
 // Typed annotations and resource owners exist only in a capture build.
 void Note(uint32_t ticket,uint32_t type,std::array<uint32_t,4>args,std::span<const uint8_t>payload)noexcept{
  try{if(active_){if(!ResourceTicket(ticket)||type<4||type>12||type==10)throw std::runtime_error("Invalid consumer resource annotation");Event(type,ticket,args,payload);}}catch(...){Finish(2);}
 }
 uint32_t KnownResource(const void*p)const noexcept{auto i=resources_.find(p);return i==resources_.end()?0:i->second.id;}
 template<class R>std::pair<uint32_t,bool>Resource(R*p,uint64_t retained_bytes=0)noexcept{
  if(!active_||!p)return {};
  try{if(auto i=resources_.find(p);i!=resources_.end())return {i->second.id,false};if(resources_.size()>=8192||retained_bytes>MaxBytes||retained_resource_bytes_>MaxBytes-retained_bytes){Finish(1);return {};}
   p->AddRef();std::shared_ptr<const void>owner(p,[](const void*q){const_cast<R*>(static_cast<const R*>(q))->Release();});
   const uint32_t id=uint32_t(resources_.size()+1);resources_.emplace(p,ResourceOwner{id,std::move(owner)});retained_resource_bytes_+=retained_bytes;return {id,true};
  }catch(...){Finish(2);return {};}
 }
 // Copy only initialized upload bytes. Never serialize D3D row padding or a
 // short source row's unwritten tail. Length metadata preserves such holes.
 void TextureRows(uint32_t ticket,uint32_t id,uint32_t face,uint32_t level,
                  std::span<const uint8_t>output,uint32_t pitch,uint32_t rows,uint32_t slices,
                  uint32_t row_bytes,uint32_t source_bytes,uint32_t source_rows,uint32_t source_slices)noexcept{
  try{if(!active_)return;if(!ResourceTicket(ticket)||!id||!pitch||!row_bytes||row_bytes>pitch||!rows||!slices||
      uint64_t(rows)*slices>SIZE_MAX/pitch||(uint64_t(rows)*slices-1)*pitch+row_bytes>output.size())throw std::runtime_error("Invalid consumed texture footprint");
   const uint64_t full=uint64_t(rows)*slices,partial=uint64_t(std::min(rows,source_rows))*std::min(slices,source_slices);
   const uint32_t written=std::min(row_bytes,source_bytes);const uint64_t payload=32+partial*written+(full-partial)*row_bytes;
   if(payload>limit_||events_>=1000000||32+payload+32>limit_-std::min(limit_,used_)){Finish(1);return;}
   Writer header(64);header(uint32_t(6),ticket,std::array<uint32_t,4>{id,face,level,0},payload,
      pitch,rows,slices,row_bytes,source_bytes,source_rows,source_slices,uint32_t(0));Raw(header.bytes);
   for(uint32_t z=0;z<slices;++z)for(uint32_t y=0;y<rows;++y){const auto n=z<source_slices&&y<source_rows?written:row_bytes;Raw(output.subspan((size_t(z)*rows+y)*pitch,n));}++events_;
   if(!partial||written==row_bytes)captured_levels_.insert({id,face,level});
  }catch(...){Finish(2);}
 }
 bool CapturedLevel(uint32_t id,uint32_t face,uint32_t level)const noexcept{return captured_levels_.contains({id,face,level});}
 bool PlannedSubresource(uint32_t id,uint32_t sub)const noexcept{return snapshot_subresources_.contains({id,sub});}
 bool PlannedPoint(uint32_t id,uint32_t sub,uint32_t ticket,uint32_t role)const noexcept{return snapshot_points_.contains({id,sub,ticket,role});}
 bool FirstDestination(uint32_t id)noexcept{try{return id&&destination_resources_.insert(id).second;}catch(...){Finish(2);return false;}}
 uint32_t PlanSnapshot(uint32_t ticket,uint32_t id,uint32_t sub,uint32_t role,std::array<uint32_t,8>shape)noexcept{
  try{if(!active_)return 0;if(!ResourceTicket(ticket)||!id||role>3||snapshot_requests_.size()>=8192)throw std::runtime_error("Invalid snapshot request");
   const auto[pitch,rows,slices,row_bytes,format,width,height,depth]=shape;
   if(!pitch||!rows||!slices||!row_bytes||row_bytes>pitch||slices!=depth||!width||!height||uint64_t(row_bytes)*rows>MaxBytes/slices)throw std::runtime_error("Invalid snapshot shape");
   const uint32_t request=uint32_t(snapshot_requests_.size()+1);Writer meta(32);meta(shape);Event(9,ticket,{request,id,sub,role},meta.bytes);if(!active_)return 0;
   snapshot_requests_.push_back({ticket,id,sub,role,pitch,rows,slices,row_bytes});snapshot_subresources_.insert({id,sub});snapshot_points_.insert({id,sub,ticket,role});return request;
  }catch(...){Finish(2);return 0;}
 }
 // Called after the GPU fence,possibly outside the draw's original scope.
 void SnapshotRows(uint32_t request,std::span<const uint8_t>mapped)noexcept{
  try{if(!active_)return;if(!request||request>snapshot_requests_.size())throw std::runtime_error("Unknown snapshot completion");auto&r=snapshot_requests_[request-1];
   if(r.fulfilled||uint64_t(r.rows)*r.slices>SIZE_MAX/r.pitch||(uint64_t(r.rows)*r.slices-1)*r.pitch+r.row_bytes>mapped.size())throw std::runtime_error("Invalid snapshot completion");
   const uint64_t bytes=uint64_t(r.row_bytes)*r.rows*r.slices;
   if(events_>=1000000||32+bytes+32>limit_-std::min(limit_,used_)){Finish(1);return;}
   Writer header(32);header(uint32_t(10),r.ticket,std::array<uint32_t,4>{request,r.id,r.sub,r.role},bytes);Raw(header.bytes);
   for(uint32_t z=0;z<r.slices;++z)for(uint32_t y=0;y<r.rows;++y)Raw(mapped.subspan((size_t(z)*r.rows+y)*r.pitch,r.row_bytes));++events_;r.fulfilled=true;
  }catch(...){Finish(2);}
 }
 void EndDraw(uint32_t ticket,bool success)noexcept{
  try{if(active_){if(ticket!=draws_)throw std::runtime_error("Consumer draw ordinal changed");Event(3,ticket,{uint32_t(success),0,0,0},{});if(!success)Finish(2);}}catch(...){Finish(2);}
 }
 void Boundary(uint32_t expected)noexcept{
  if(finished_)return;
  try{Open();const bool fulfilled=std::all_of(snapshot_requests_.begin(),snapshot_requests_.end(),[](const auto&r){return r.fulfilled;});Finish(draws_==expected&&fulfilled?0u:2u);}catch(...){Finish(2);finished_=true;Unlock();}
 }
 void Finish(uint32_t reason)noexcept{
  if(!active_)return;
  try{Writer w(32);w(uint32_t(0xffffffff),draws_,std::array<uint32_t,4>{reason,events_,0,0},uint64_t(0));Raw(w.bytes);file_.close();if(!file_)throw std::runtime_error("Consumer close failed");active_=false;finished_=true;resources_.clear();completion_sinks_.clear();readback_destinations_.clear();retained_resource_bytes_=0;Unlock();if(!reason)std::filesystem::rename(root_/"consumer-inputs.partial",root_/"consumer-inputs.bin");}
  catch(...){active_=false;finished_=true;file_.close();resources_.clear();completion_sinks_.clear();readback_destinations_.clear();retained_resource_bytes_=0;Unlock();}
 }
};
struct ConsumerInputScope;
inline thread_local ConsumerInputScope*consumer_input_scope=nullptr;
struct ConsumerInputScope {
 ConsumerInputTrace*sink;uint32_t ticket,kind;bool resource_only;int exceptions;ConsumerInputScope*previous;
 ConsumerInputScope(ConsumerInputTrace*s,uint32_t t,uint32_t kind,const gpu::State&state,uint32_t resource_sequence=0):sink((t||resource_sequence)?s:nullptr),ticket(resource_sequence?(0x80000000u|resource_sequence):t),kind(resource_sequence?5u:kind),resource_only(resource_sequence!=0),exceptions(std::uncaught_exceptions()),previous(consumer_input_scope){consumer_input_scope=this;if(sink&&!resource_only)sink->Begin(ticket,kind,state);}
 ~ConsumerInputScope(){if(sink&&!resource_only)sink->EndDraw(ticket,std::uncaught_exceptions()==exceptions);consumer_input_scope=previous;}
 ConsumerInputScope(const ConsumerInputScope&)=delete;ConsumerInputScope&operator=(const ConsumerInputScope&)=delete;
};
struct ConsumerOperationScope;
inline thread_local ConsumerOperationScope*consumer_operation_scope=nullptr;
struct ConsumerOperationScope{
 ConsumerInputTrace*sink;uint32_t sequence=0,opcode;int exceptions;bool ended=false;ConsumerOperationScope*previous;
 ConsumerOperationScope(ConsumerInputTrace*s,uint32_t op,uint32_t draw_ticket,std::span<const uint8_t>metadata):sink(s),opcode(op),exceptions(std::uncaught_exceptions()),previous(consumer_operation_scope){consumer_operation_scope=this;if(sink)sequence=sink->BeginOperation(op,draw_ticket,metadata);}
 void End()noexcept{if(!ended){ended=true;if(sink)sink->EndOperation(sequence,opcode,std::uncaught_exceptions()==exceptions);}}
 ~ConsumerOperationScope(){End();consumer_operation_scope=previous;}
 ConsumerOperationScope(const ConsumerOperationScope&)=delete;ConsumerOperationScope&operator=(const ConsumerOperationScope&)=delete;
};
// Observe already-read/copied bytes, never chase a borrowed pointer here.
inline void ConsumedInput(uint32_t stage,std::array<uint32_t,3>args,std::span<const uint8_t>bytes)noexcept{
 if(auto*s=consumer_input_scope;s&&s->sink)s->sink->Bytes(s->ticket,stage,args,bytes);
}
inline bool ObservingConsumerInput()noexcept{return consumer_input_scope&&consumer_input_scope->sink&&consumer_input_scope->sink->Active();}
} // namespace temp_recomp
