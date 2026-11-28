// Native attributes for a compiler-proven gather loop. Original CPU math stays
// between calls. Borrowed metadata/backing;no packet/vertex/index/image buffers.
#pragma once
#include "native_gather_read_plan.h"
#include "../analysis/vertex_attribute_writer.h"
#include <type_traits>
namespace temp_recomp {
struct NativeGatherPrimitiveCall {
    uint32_t return_pc,refill_return_pc;VertexAttributeWriterKind kind;uint32_t slot;
    int32_t stack_offset;NativeGatherWitness witness;
};
struct NativeGatherPrimitivePath {std::span<const NativeGatherPrimitiveCall>calls;};
struct NativeGatherPrimitiveRegion {
    NativeGatherReadRegion reads{};uint32_t primitive=0;std::span<const NativeGatherPrimitivePath>paths{};
private:
    NativeGatherPathSelection selection_{};
    bool prepared_=false;
    NativeGatherReadRegion prepared_reads_{};
    std::span<const NativeGatherPrimitivePath>prepared_paths_{};
    static constexpr bool SavedRegister(uint32_t reg){return reg==3||reg==5||reg==6||reg==7;}
    // Only constant evaluation may create this proof. Its backing arrays are
    // constant expressions; writable runtime descriptors use the full checks.
    constexpr void Prepare(){
        if(reads.end<=reads.begin||reads.end-reads.begin<5||reads.end-reads.begin>4096||
           paths.empty()||paths.size()!=reads.paths.size())throw "Invalid static gather region";
        const int64_t first=reads.frame_begin,last=first+reads.frame_bytes;
        for(size_t path=0;path<paths.size();++path){const auto calls=paths[path].calls;
            if(calls.empty()||calls.size()>16||calls.back().slot!=0)throw "Invalid static gather schedule";
            unsigned positions=0;
            for(const auto&call:calls){const unsigned kind=unsigned(call.kind);constexpr uint32_t args[]={12,20,20,8};
                if(kind>=4||call.slot>=16||call.refill_return_pc<0x10000||uint64_t(call.refill_return_pc)+1>UINT32_MAX||
                   call.return_pc<reads.begin+5||call.return_pc>reads.end||uint64_t(call.witness.pc)+5!=call.return_pc||
                   !SavedRegister(call.witness.reg)||call.witness.reg==reads.counter_register||!call.witness.index.scale||
                   call.witness.index.scale>4096||call.witness.index.stride_word!=INT32_MIN||
                   call.witness.index.kind!=reads.paths[path].checkpoint.index.kind||
                   (call.witness.index.kind==NativeGatherIndexKind::Indirect16&&call.witness.index.table!=reads.paths[path].checkpoint.index.table))throw "Invalid static gather call";
                const int64_t low=int64_t(call.stack_offset)-(kind==3?8:4)-4,high=int64_t(call.stack_offset)+args[kind]+4;
                if(low<first||high>last)throw "Static gather call exceeds frame";
                for(auto word:reads.immutable_words)if(low<int64_t(word)+4&&int64_t(word)<high)throw "Static gather call overwrites immutable word";
                if(!call.slot)++positions;
            }
            if(positions!=1)throw "Static gather schedule requires one position";
        }
        prepared_reads_=reads;prepared_paths_=paths;prepared_=true;
    }
public:
    constexpr NativeGatherPrimitiveRegion()=default;
    constexpr NativeGatherPrimitiveRegion(NativeGatherReadRegion r,uint32_t p,std::span<const NativeGatherPrimitivePath>schedule):reads(r),primitive(p),paths(schedule),selection_(r){
        if(std::is_constant_evaluated())Prepare();
    }
    constexpr const NativeGatherPathSelection& ReadSelection()const{return selection_;}
    constexpr bool Prepared()const{
        const auto&a=reads;const auto&b=prepared_reads_;
        return prepared_&&a.begin==b.begin&&a.end==b.end&&a.counter_register==b.counter_register&&
            a.frame_begin==b.frame_begin&&a.frame_bytes==b.frame_bytes&&
            a.immutable_words.data()==b.immutable_words.data()&&a.immutable_words.size()==b.immutable_words.size()&&
            a.paths.data()==b.paths.data()&&a.paths.size()==b.paths.size()&&
            paths.data()==prepared_paths_.data()&&paths.size()==prepared_paths_.size();
    }
};

// A compiler-created checkpoint binds one immutable region and a certified
// original index-load location. It owns no source data or mapping results.
class NativeGatherCheckpoint {
    const NativeGatherPrimitiveRegion*region_;uint32_t pc_;
    consteval NativeGatherCheckpoint(const NativeGatherPrimitiveRegion&r,uint32_t pc):region_(&r),pc_(pc){
        bool known=false;for(const auto&path:r.reads.paths)known|=path.checkpoint.pc==pc;
        if(!known)throw "Unknown constant native gather checkpoint";
    }
    friend consteval NativeGatherCheckpoint BindNativeGatherCheckpoint(const NativeGatherPrimitiveRegion&,uint32_t);
public:
    constexpr bool Matches(const NativeGatherPrimitiveRegion&r)const{return region_==&r;}
    constexpr uint32_t Pc()const{return pc_;}
    constexpr const NativeGatherReadRegion& Reads()const{return region_->reads;}
};
consteval NativeGatherCheckpoint BindNativeGatherCheckpoint(const NativeGatherPrimitiveRegion&r,uint32_t pc){return {r,pc};}

// Compiler/caller certifies the exact original body and linked helpers cannot
// write the immutable frame inputs or saved roots between native writers.
// Host operations are the known pure attribute/arena operations; backing and
// logical input synchronization remain held. Every drain must revalidate.
class NativeGatherBodyProof {
    const NativeGatherPrimitiveRegion*region_;
    consteval explicit NativeGatherBodyProof(const NativeGatherPrimitiveRegion&r):region_(&r){
        if(!r.Prepared())throw "Verified gather body requires immutable prepared metadata";
    }
    friend consteval NativeGatherBodyProof BindProvedNativeGatherBody(const NativeGatherPrimitiveRegion&);
public:
    constexpr bool Matches(const NativeGatherPrimitiveRegion&r)const{return region_==&r;}
};
consteval NativeGatherBodyProof BindProvedNativeGatherBody(const NativeGatherPrimitiveRegion&r){return NativeGatherBodyProof(r);}

// Fixed call ABI and exact per-path ordinal from immutable schedules.
template<size_t Paths>class NativeGatherCallProof;
template<const NativeGatherPrimitiveRegion&Region,uint32_t Pc>consteval auto PrepareNativeGatherCall();
template<size_t Paths>class NativeGatherCallProof {
    static_assert(Paths>0&&Paths<=128);
    const NativeGatherPrimitiveRegion*region_;const NativeGatherPrimitiveCall*call_=nullptr;
    std::array<uint8_t,Paths>positions_{};
    consteval explicit NativeGatherCallProof(const NativeGatherPrimitiveRegion&r):region_(&r){positions_.fill(255);}
    template<const NativeGatherPrimitiveRegion&Region,uint32_t Pc>friend consteval auto PrepareNativeGatherCall();
    friend class NativeGatherPrimitiveTransaction;
public:
    constexpr VertexAttributeWriterKind Kind()const{return call_->kind;}
};
template<const NativeGatherPrimitiveRegion&Region,uint32_t Pc>consteval auto PrepareNativeGatherCall(){
    static_assert(Region.Prepared(),"Gather call preparation requires immutable prepared schedules");
    NativeGatherCallProof<Region.paths.size()>result(Region);
    for(size_t path=0;path<Region.paths.size();++path){const auto calls=Region.paths[path].calls;
        for(size_t at=0;at<calls.size();++at){const auto&call=calls[at];if(call.return_pc!=Pc)continue;
            if(result.positions_[path]!=255)throw "Repeated gather call within one path";
            if(result.call_&&(result.call_->kind!=call.kind||result.call_->slot!=call.slot||result.call_->stack_offset!=call.stack_offset||result.call_->refill_return_pc!=call.refill_return_pc||
                result.call_->witness.reg!=call.witness.reg||result.call_->witness.index.scale!=call.witness.index.scale))throw "Ambiguous gather call ABI/witness";
            result.positions_[path]=uint8_t(at);if(!result.call_)result.call_=&call;
        }
    }
    if(!result.call_)throw "Unknown gather call site";return result;
}

class NativeGatherPrimitiveTransaction {
    struct Admission {NativeConstantBatchArena arena;NativeBatchSpan cell,frame;uint32_t stack,control;};
    const NativeGatherPrimitiveRegion*region_;Admission admission_;
    std::array<NativeBatchSpan,2>writes_;std::array<NativeBatchSpan,1>controls_;
    NativeGatherReadPlan reads_;
    uint32_t cursor_,read_,position_=0,fp_status_=0;bool first_=true,body_verified_=false;
    template<size_t N>static std::true_type CallProofType(const NativeGatherCallProof<N>*);
    static std::false_type CallProofType(...);
    [[noreturn]]static void Reject(){throw std::runtime_error("Native gather primitive contract rejected; original packet writer disabled");}
    static uint32_t Add(uint32_t root,int64_t offset,uint32_t bytes){const int64_t at=int64_t(root)+offset;if(at<0||at>UINT32_MAX||!InlineSpan(uint32_t(at),bytes))Reject();return uint32_t(at);}
    static bool Covers(NativeBatchSpan s,uint32_t at,uint32_t bytes){return bytes&&at>=s.address&&uint64_t(at)+bytes<=uint64_t(s.address)+s.bytes;}
    static bool Saved(uint32_t r){return r==3||r==5||r==6||r==7;}
    template<class Context,class Host>static Admission Admit(const Context&ctx,const NativeGatherPrimitiveRegion&r,Host&host,const NativeGatherBodyProof*proof){
        if(proof&&!proof->Matches(r))Reject();
        if(!r.primitive||r.primitive>10||ctx.df||!host.Ready(r.primitive)||host.VertexCount()!=0)Reject();
        Admission a{host.Arena(),host.DeviceCell(),{},ctx.esp,host.FpControl()&~0x3fu};const auto device=host.Device();
        if((a.control&0x1f80)!=0x1f80||a.cell.bytes!=4||device.address!=a.arena.device||device.bytes!=a.arena.device_bytes||
           !InlineSpan(a.cell.address,4)||!InlineSpan(device.address,device.bytes)||a.arena.scratch_bytes<0x10000||(a.arena.scratch_bytes&0xfff)||
           !InlineSpan(a.arena.scratch,a.arena.scratch_bytes)||a.arena.cursor<a.arena.scratch||((a.arena.cursor|a.arena.read_cursor)&3)||
           a.arena.read_cursor<a.arena.scratch||a.arena.read_cursor>a.arena.cursor||uint64_t(a.arena.cursor)>uint64_t(a.arena.scratch)+a.arena.scratch_bytes||
           uint64_t(a.arena.threshold)!=uint64_t(a.arena.scratch)+a.arena.scratch_bytes-0x1000||
           !host.Mapped(a.cell.address,4)||!host.Mapped(device.address,device.bytes)||!host.Mapped(a.arena.scratch,a.arena.scratch_bytes)||host.Read(a.cell.address)!=device.address)Reject();
        a.frame={Add(a.stack,r.reads.frame_begin,r.reads.frame_bytes),r.reads.frame_bytes};return a;
    }
    template<class Host>void Arena(Host&host)const{
        const auto a=host.Arena();const auto&original=admission_.arena;
        if(a.cursor!=cursor_||a.read_cursor!=read_||a.threshold!=original.threshold||a.scratch!=original.scratch||a.scratch_bytes!=original.scratch_bytes||
           a.device!=original.device||a.device_bytes!=original.device_bytes||host.Read(admission_.cell.address)!=original.device||!host.Ready(region_->primitive))Reject();
    }
    template<class Host>void MergeFp(Host&host){if(fp_status_){host.MergeFpStatus(fp_status_);fp_status_=0;}}
    template<int Known,auto Fixed=nullptr,class Context,class Host>void StoreImpl(Context&ctx,Host&host,VertexAttributeWriterKind dynamic_kind){
        if constexpr(Fixed!=nullptr){static_assert(decltype(CallProofType(Fixed))::value,"A genuine prepared gather call is required");static_assert(Known>=0&&Fixed->Kind()==VertexAttributeWriterKind(Known));if(Fixed->region_!=region_)Reject();}
        const auto kind=Known<0?dynamic_kind:VertexAttributeWriterKind(Known);const unsigned index=unsigned(kind);
        constexpr uint32_t args[]={12,20,20,8},packet[]={12,20,8,8};uint32_t incoming_fp=host.FpControl();
        if(index>=4||ctx.df||(incoming_fp&~0x3fu)!=admission_.control||reads_.CompletedVertices()>=reads_.PlannedVertices())Reject();
        const auto&call=[&]()->const NativeGatherPrimitiveCall&{
            if constexpr(Fixed!=nullptr){
                if(Fixed->positions_[reads_.SelectedPath()]!=position_)Reject();return *Fixed->call_;
            }else{
                const auto calls=region_->paths[reads_.SelectedPath()].calls;
                if(position_>=calls.size())Reject();return calls[position_];
            }
        }();
        if constexpr(Fixed!=nullptr){
            if(int64_t(ctx.esp)!=int64_t(admission_.stack)+call.stack_offset)Reject();
        }else if(call.kind!=kind||ctx.esp!=Add(admission_.stack,call.stack_offset,4+args[index]))Reject();
        const uint32_t return_pc=host.Read(ctx.esp),raw_slot=host.Read(ctx.esp+4);
        const uint32_t normalized_slot=kind==VertexAttributeWriterKind::Float4&&raw_slot==UINT32_MAX?0:raw_slot;
        if(return_pc!=call.return_pc||normalized_slot!=call.slot)Reject();
        const uint32_t slot=[&](){if constexpr(Fixed!=nullptr)return Fixed->call_->slot;else return normalized_slot;}();
        if constexpr(Fixed!=nullptr){
            if(body_verified_)reads_.template CheckWriterStatic<Fixed->call_->witness.reg,Fixed->region_->reads.counter_register,Fixed->call_->witness.index.scale,false>(Fixed->region_->reads,ctx,host);
            else reads_.template CheckWriterStatic<Fixed->call_->witness.reg,Fixed->region_->reads.counter_register,Fixed->call_->witness.index.scale,true>(Fixed->region_->reads,ctx,host);
        }else if(body_verified_)reads_.template CheckWriterImpl<false>(ctx,call.witness,host);else reads_.CheckWriter(ctx,call.witness,host);
        Arena(host);
        const std::array<uint32_t,4>a={host.Read(ctx.esp+8),args[index]>8?host.Read(ctx.esp+12):0,args[index]>12?host.Read(ctx.esp+16):0,args[index]>16?host.Read(ctx.esp+20):0};
        if(first_&&read_!=cursor_){
            if(!host.QueuedPrefixComplete(read_,cursor_))Reject();
            host.SuspendBacking();try{fp_status_|=host.Drain(cursor_)&0x3fu;}catch(...){host.ResumeBacking();throw;}
            host.ResumeBacking();read_=cursor_;reads_.Revalidate(ctx,host);Arena(host);
            if(host.VertexCount()!=0||(host.FpControl()&~0x3fu)!=admission_.control||host.Read(ctx.esp)!=return_pc||host.Read(ctx.esp+4)!=raw_slot)Reject();
            for(unsigned n=0;n<(args[index]-4)/4;++n)if(host.Read(ctx.esp+8+n*4)!=a[n])Reject();
        }
        const bool rewind=cursor_>=admission_.arena.threshold;const uint32_t begin=rewind?admission_.arena.scratch:cursor_;
        if(uint64_t(begin)+packet[index]>uint64_t(admission_.arena.scratch)+admission_.arena.scratch_bytes)Reject();
        host.Write(ctx.esp-4,ctx.esi);if(index==3)host.Write(ctx.esp-8,ctx.edi);
        if(rewind){host.Write(ctx.esp-(index==3?8:4)-4,call.refill_return_pc);incoming_fp|=fp_status_;MergeFp(host);host.Rewind(begin,admission_.arena.threshold);}
        if constexpr(Known>=0)fp_status_|=host.template AttributesKnown<VertexAttributeWriterKind(Known)>(slot,a,incoming_fp)&0x3fu;
        else fp_status_|=host.Attributes(kind,slot,a,incoming_fp)&0x3fu;
        if(index==0){ctx.ecx=a[0];ctx.edx=a[1];}
        else if(index==1){ctx.ecx=a[2];ctx.edx=a[3];}
        else if(index==2){ctx.ecx=(a[0]&255)|((a[1]&255)<<8)|((a[2]&255)<<16)|((a[3]&255)<<24);ctx.edx=a[0]&255;}
        else{ctx.ecx=a[0]&0xff00ff00;ctx.edx=(a[0]&0xff00ff00)|((a[0]&255)<<16)|((a[0]>>16)&255);}
        cursor_=begin+packet[index];read_=cursor_;host.Publish(cursor_);ctx.eax=cursor_;ctx.esp+=4+args[index];first_=false;
        ++position_;if(slot==0){reads_.Advance();position_=0;}
    }
public:
    template<class Context,class Host>NativeGatherPrimitiveTransaction(const Context&ctx,const NativeGatherPrimitiveRegion&r,Host&host,const NativeGatherBodyProof*proof=nullptr):region_(&r),admission_(Admit(ctx,r,host,proof)),
        writes_{{{admission_.arena.scratch,admission_.arena.scratch_bytes},{admission_.arena.device,admission_.arena.device_bytes}}},controls_{{admission_.cell}},
        reads_(ctx,r.reads,host,writes_,controls_,&r.ReadSelection()),cursor_(admission_.arena.cursor),read_(admission_.arena.read_cursor),body_verified_(proof!=nullptr){
        if(r.reads.end-r.reads.begin<5||r.paths.size()!=r.reads.paths.size())Reject();
        // Prepared schedules already prove every call fits the admitted frame.
        // Mapping,physical ownership,code identity and live arguments remain
        // checked by the read plan and writer path,including after drains.
        if(!r.Prepared())for(size_t path=0;path<r.paths.size();++path){const auto calls=r.paths[path].calls;
            if(calls.empty()||calls.size()>16||calls.back().slot!=0)Reject();unsigned positions=0;
            for(const auto&call:calls){const unsigned kind=unsigned(call.kind);constexpr uint32_t args[]={12,20,20,8};
                if(kind>=4||call.slot>=16||!InlineSpan(call.refill_return_pc,1)||call.return_pc<r.reads.begin+5||call.return_pc>r.reads.end||
                   uint64_t(call.witness.pc)+5!=call.return_pc||!Saved(call.witness.reg)||call.witness.reg==r.reads.counter_register||
                   !call.witness.index.scale||call.witness.index.scale>4096||call.witness.index.stride_word!=INT32_MIN||
                   call.witness.index.kind!=r.reads.paths[path].checkpoint.index.kind||
                   (call.witness.index.kind==NativeGatherIndexKind::Indirect16&&call.witness.index.table!=r.reads.paths[path].checkpoint.index.table))Reject();
                const uint32_t saved=kind==3?8:4,at=Add(admission_.stack,call.stack_offset,args[kind]+4);
                if(at<0x10000+saved+4||!Covers(admission_.frame,at-saved-4,args[kind]+4+saved+4))Reject();
                for(auto word:r.reads.immutable_words)if(InlineOverlap(at-saved-4,args[kind]+4+saved+4,Add(admission_.stack,word,4),4))Reject();
                if(!call.slot)++positions;
            }if(positions!=1)Reject();
        }
    }
    NativeGatherPrimitiveTransaction(const NativeGatherPrimitiveTransaction&)=delete;
    NativeGatherPrimitiveTransaction&operator=(const NativeGatherPrimitiveTransaction&)=delete;
    NativeGatherPrimitiveTransaction(NativeGatherPrimitiveTransaction&&)=delete;
    NativeGatherPrimitiveTransaction&operator=(NativeGatherPrimitiveTransaction&&)=delete;
private:
    template<class Context,class Host>bool SelectedCheckpoint(const Context&ctx,uint32_t pc,Host&host){
        if(!reads_.MatchesCheckpoint(pc))return false;
        if(position_||host.VertexCount()!=reads_.CompletedVertices())Reject();Arena(host);reads_.StartIteration(ctx,pc,host);return true;
    }
public:
    template<class Context,class Host>bool Index(const Context&ctx,uint32_t pc,Host&host){
        bool known=false;for(const auto&p:region_->reads.paths)known|=p.checkpoint.pc==pc;if(!known)Reject();
        return SelectedCheckpoint(ctx,pc,host);
    }
    template<class Context,class Host>bool Index(const Context&ctx,const NativeGatherCheckpoint&checkpoint,Host&host){
        if(!checkpoint.Matches(*region_))Reject();
        return SelectedCheckpoint(ctx,checkpoint.Pc(),host);
    }
    template<const NativeGatherCheckpoint&Checkpoint,class Context,class Host>bool IndexStatic(const Context&ctx,Host&host){
        if(!Checkpoint.Matches(*region_))Reject();
        if(!reads_.MatchesCheckpoint(Checkpoint.Pc()))return false;
        if(position_||host.VertexCount()!=reads_.CompletedVertices())Reject();
        Arena(host);reads_.template StartIterationStatic<Checkpoint.Reads()>(ctx,Checkpoint.Pc(),host);return true;
    }
    template<class Context,class Host>void Store(Context&ctx,Host&host,VertexAttributeWriterKind kind){StoreImpl<-1>(ctx,host,kind);}
    template<VertexAttributeWriterKind Known,class Context,class Host>void StoreKnown(Context&ctx,Host&host){static_assert(unsigned(Known)<4);StoreImpl<int(Known)>(ctx,host,Known);}
    template<const auto&Proof,class Context,class Host>void StoreStatic(Context&ctx,Host&host){StoreImpl<int(Proof.Kind()),&Proof>(ctx,host,Proof.Kind());}
    template<class Context,class Host>void Complete(const Context&ctx,Host&host){
        if(position_||ctx.df||(host.FpControl()&~0x3fu)!=admission_.control||host.VertexCount()!=reads_.PlannedVertices())Reject();
        reads_.Complete(ctx,host);Arena(host);MergeFp(host);
    }
    uint32_t CompletedVertices()const{return reads_.CompletedVertices();}
    uint32_t PlannedVertices()const{return reads_.PlannedVertices();}
    uint32_t SelectedPath()const{return reads_.SelectedPath();}
};
} // namespace temp_recomp
