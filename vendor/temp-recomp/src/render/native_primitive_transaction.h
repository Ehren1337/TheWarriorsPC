// One compiler-proven counted primitive. Borrowed descriptors/backing;no heap.
// Original calculations remain between Store calls. Host holds graphics and
// mapped-backing leases. Callers still own logical input lifetime/concurrent writes.
#pragma once
#include "native_constant_batch_plan.h"
#include "../analysis/vertex_attribute_writer.h"
#include "../analysis/primitive_loop_limits.h"
#include <stdexcept>
namespace temp_recomp {
struct NativePrimitiveField {uint32_t offset,bytes,alignment;};
struct NativePrimitiveSource {
    uint32_t register_index,stride;int32_t bias;std::span<const NativePrimitiveField>fields;
    // Indexed mode may borrow a fixed frame pointer or a nullable saved root.
    // Nullable guards hold the normalized base, not the advanced pointer.
    bool stack_root=false,nullable=false;
    int32_t word_from_stack=0,presence_word_from_stack=0;
    bool presence_from_root=false;
};
struct NativePrimitiveGlobal {uint32_t address,bytes,alignment;};
struct NativePrimitiveRootWitness {uint32_t source,register_index;int32_t word_from_stack,offset;};
struct NativePrimitiveCall {uint32_t return_pc,refill_return_pc;VertexAttributeWriterKind kind;uint32_t slot;int32_t stack_offset;std::span<const NativePrimitiveRootWitness>roots{};};
struct NativePrimitiveSchedule {std::span<const NativePrimitiveCall>calls;uint32_t present_sources=UINT32_MAX;};
struct NativePrimitiveRegion;
// Only a constant evaluation can create this proof. Its borrowed schedules
// must therefore be readable constants, not mutable runtime backing.
class NativePrimitiveScheduleProof {
    std::span<const NativePrimitiveSchedule> schedules_{};
    uint32_t begin_=0,end_=0,frame_bytes_=0,fixed_=0,group_=0;
    int32_t frame_begin_=0,count_word_=0,lowest_=0;
    bool stack_count_=false;
    std::span<const NativePrimitiveField> fields_{};
    std::span<const NativePrimitiveGlobal> globals_{};
    uint32_t stride_=0,first_=UINT32_MAX,last_=0,source_residues_=0xffffu;

    friend consteval NativePrimitiveRegion PrepareNativePrimitiveRegion(NativePrimitiveRegion);
public:
    constexpr bool Matches(const NativePrimitiveRegion&)const;
    bool StackValid(uint32_t stack)const{return int64_t(stack)+lowest_>=0x10000;}
    uint32_t FirstField()const{return first_;}
    uint32_t LastField()const{return last_;}
    bool SourceAligned(uint32_t source)const{return ((source_residues_>>(source&15))&1)!=0;}

};
struct NativePrimitiveRegion {
    uint32_t begin,end,primitive,stride,counter_register;
    int32_t source_word_from_stack,frame_begin;uint32_t frame_bytes;
    std::span<const NativePrimitiveField>fields;std::span<const NativePrimitiveGlobal>globals;
    std::span<const NativePrimitiveSchedule>schedules;
    bool(*valid_helpers)();
    // UINT32_MAX keeps the original stack-word root. Register roots are
    // compiler-proven non-empty bodies entered after all opaque setup.
    uint32_t source_register=UINT32_MAX;int32_t source_bias=0;
    uint32_t fixed_vertices=0; // No source stream or counter in this mode.
    uint32_t vertices_per_iteration=1;
    bool stack_count=false;int32_t count_word_from_stack=0;
    std::span<const NativePrimitiveSource>sources{};
    // Saved index starts at zero and increases toward an immutable frame limit.
    bool indexed_count=false;
    // Decreasing saved count with mutable roots proved at every writer boundary.
    bool witnessed_sources=false;
    NativePrimitiveScheduleProof schedule_proof{};
};
constexpr bool NativePrimitiveScheduleProof::Matches(const NativePrimitiveRegion&r)const{
    return !schedules_.empty()&&r.sources.empty()&&!r.indexed_count&&!r.witnessed_sources&&
        r.schedules.data()==schedules_.data()&&r.schedules.size()==schedules_.size()&&
        r.begin==begin_&&r.end==end_&&r.frame_begin==frame_begin_&&r.frame_bytes==frame_bytes_&&
        r.fixed_vertices==fixed_&&r.vertices_per_iteration==group_&&r.stack_count==stack_count_&&r.count_word_from_stack==count_word_&&
        r.stride==stride_&&r.fields.data()==fields_.data()&&r.fields.size()==fields_.size()&&
        r.globals.data()==globals_.data()&&r.globals.size()==globals_.size();
}
consteval NativePrimitiveRegion PrepareNativePrimitiveRegion(NativePrimitiveRegion r){
    // Multi-source/indexed/witnessed variants retain their complete admission
    // validator. This proof covers only immutable single-source/fixed schedules.
    if(!r.sources.empty()||r.indexed_count||r.witnessed_sources)return r;
    if(r.end<=r.begin||r.end-r.begin>4096||r.schedules.empty()||r.schedules.size()>kPrimitiveMaxSchedules||
       !r.frame_bytes||!r.vertices_per_iteration||r.vertices_per_iteration>kPrimitiveMaxCalls)throw "Invalid static primitive region";

    // These descriptors have constant-evaluated backing. Live source addresses,
    // mappings,physical aliases and ownership are still checked at entry/drain.
    if(r.fields.size()>kPrimitiveMaxFields||r.globals.size()>kPrimitiveMaxGlobals)throw "Invalid static primitive field budget";
    uint32_t field_first=UINT32_MAX,field_last=0,residues=0xffffu;
    for(auto f:r.fields){
        if(!f.bytes||!f.alignment||(f.alignment&(f.alignment-1))||f.alignment>16||uint64_t(f.offset)+f.bytes>r.stride||r.stride%f.alignment)throw "Invalid static primitive field";
        field_first=std::min(field_first,f.offset);field_last=std::max(field_last,f.offset+f.bytes);
        for(unsigned i=0;i<16;++i)if((i+f.offset)&(f.alignment-1))residues&=~(1u<<i);
    }
    for(auto g:r.globals)if(!g.bytes||!g.alignment||(g.alignment&(g.alignment-1))||g.alignment>16||g.address<0x10000||uint64_t(g.address)+g.bytes>UINT32_MAX||g.address%g.alignment)throw "Invalid static primitive global";
    int64_t lowest=INT32_MAX;
    const int64_t first=r.frame_begin,last=first+r.frame_bytes;
    for(auto schedule:r.schedules){
        if(schedule.calls.size()<(r.fixed_vertices?1u:2u)||schedule.calls.size()>kPrimitiveMaxCalls||schedule.present_sources!=UINT32_MAX)throw "Invalid static primitive schedule";
        unsigned positions=0;
        for(size_t i=0;i<schedule.calls.size();++i){const auto&c=schedule.calls[i];const unsigned kind=unsigned(c.kind);constexpr uint32_t args[]={12,20,20,8};
            if(kind>=4||c.slot>=16||c.refill_return_pc<0x10000||c.refill_return_pc==UINT32_MAX||r.begin>UINT32_MAX-5||c.return_pc<r.begin+5||c.return_pc>r.end||!c.roots.empty())throw "Invalid static primitive call";
            const int64_t low=int64_t(c.stack_offset)-(kind==3?8:4)-4,high=int64_t(c.stack_offset)+args[kind]+4;
            if(low<first||high>last)throw "Static primitive call exceeds frame";
            if(r.stack_count&&low<int64_t(r.count_word_from_stack)+4&&r.count_word_from_stack<high)throw "Static primitive call overwrites count";
            if(c.slot==0){++positions;if(!r.fixed_vertices&&r.vertices_per_iteration==1&&i+1!=schedule.calls.size())throw "Static primitive position is not last";}
            lowest=std::min(lowest,low);
        }
        if(positions!=(r.fixed_vertices?r.fixed_vertices:r.vertices_per_iteration)||schedule.calls.back().slot!=0)throw "Invalid static primitive position count";
    }
    auto&p=r.schedule_proof;p.schedules_=r.schedules;p.begin_=r.begin;p.end_=r.end;p.frame_begin_=r.frame_begin;p.frame_bytes_=r.frame_bytes;
    p.fixed_=r.fixed_vertices;p.group_=r.vertices_per_iteration;p.stack_count_=r.stack_count;p.count_word_=r.count_word_from_stack;p.lowest_=int32_t(lowest);
    p.fields_=r.fields;p.globals_=r.globals;p.stride_=r.stride;p.first_=field_first;p.last_=field_last;p.source_residues_=residues;

    return r;
}
class NativePrimitiveCallProof {
    const NativePrimitiveRegion*region_=nullptr;
    const NativePrimitiveCall*call_=nullptr;
    std::array<uint32_t,kPrimitiveMaxCalls>masks_{};
    bool stable_fp_control_=false;
    friend consteval NativePrimitiveCallProof PrepareControlStableNativePrimitiveCall(const NativePrimitiveRegion&,uint32_t);
    friend consteval NativePrimitiveCallProof PrepareNativePrimitiveCall(const NativePrimitiveRegion&,uint32_t);
    friend class NativePrimitiveTransaction;
};
consteval NativePrimitiveCallProof PrepareNativePrimitiveCall(const NativePrimitiveRegion&r,uint32_t return_pc){
    if(!r.schedule_proof.Matches(r))throw "Call preparation requires an immutable proven schedule";
    NativePrimitiveCallProof result;result.region_=&r;bool found=false;
    for(size_t i=0;i<r.schedules.size();++i)for(size_t j=0;j<r.schedules[i].calls.size();++j){const auto&c=r.schedules[i].calls[j];
        if(c.return_pc!=return_pc)continue;
        if(found&&(c.kind!=result.call_->kind||c.slot!=result.call_->slot||c.stack_offset!=result.call_->stack_offset||c.refill_return_pc!=result.call_->refill_return_pc))throw "Ambiguous primitive call";
        result.call_=&c;found=true;result.masks_[j]|=1u<<i;
    }if(!found)throw "Unknown primitive call";return result;
}
// Image compiler may select this only for its strict, hook-free instruction
// whitelist: no FP-control writes or opaque calls between the recognized writers.
// Native bit-only non-position stores preserve host controls and do not consume
// incoming sticky status. Position capture still needs an exact live snapshot.
// This contract does not permit changing FP controls during the owned region.
consteval NativePrimitiveCallProof PrepareControlStableNativePrimitiveCall(const NativePrimitiveRegion&r,uint32_t pc){
    auto p=PrepareNativePrimitiveCall(r,pc);p.stable_fp_control_=true;return p;
}
class NativePrimitiveTransaction {
    const NativePrimitiveRegion*region_;uint32_t stack_,count_,source_=0,vertices_=0,position_=0,mask_=0,fp_status_=0,control_=0;
    NativeConstantBatchArena arena_{};NativeBatchSpan frame_{},source_span_{},cell_{};
    struct SourceState {uint32_t raw;NativeBatchSpan span;};
    std::array<SourceState,kPrimitiveMaxWitnessSources>sources_{};
    uint32_t cursor_=0,read_=0,schedule_mask_=0;bool first_=true;
    [[noreturn]]static void Reject(){throw std::runtime_error("Native primitive contract rejected; original attribute packet writer disabled");}
    static uint32_t Add(uint32_t root,int64_t offset,uint32_t bytes){const int64_t a=int64_t(root)+offset;if(a<0||a>UINT32_MAX||!InlineSpan(uint32_t(a),bytes))Reject();return uint32_t(a);}
    template<class Context>static uint32_t Counter(const Context&c,unsigned r){switch(r){
        case 0:return c.eax;case 1:return c.ecx;case 2:return c.edx;case 3:return c.ebx;case 5:return c.ebp;case 6:return c.esi;case 7:return c.edi;default:Reject();}}
    static bool SavedSource(unsigned r){return r==3||r==5||r==6||r==7;}
    template<class Context>void CheckSourceProgress(const Context&ctx,uint32_t iterations)const{
        for(size_t i=0;i<region_->sources.size();++i){const auto&s=region_->sources[i];
            // The final unused pointer may wrap exactly as the original x86
            // ADD. All actually read spans were separately checked not to wrap.
            if(!s.stack_root&&Counter(ctx,s.register_index)!=uint32_t(uint64_t(sources_[i].raw)+uint64_t(iterations)*s.stride))Reject();
        }
    }
    template<class Context,class Host>uint32_t Count(const Context&ctx,Host&host)const{
        if(region_->indexed_count){const auto index=Counter(ctx,region_->counter_register);if(index>count_)Reject();return count_-index;}
        return region_->stack_count?host.Read(Add(stack_,region_->count_word_from_stack,4)):Counter(ctx,region_->counter_register);
    }
    template<class Host>void CheckIndexedWords(Host&host)const{
        if(!region_->indexed_count&&!region_->witnessed_sources)return;
        if(host.Read(Add(stack_,region_->count_word_from_stack,4))!=count_)Reject();
        if(!region_->indexed_count)return;
        for(size_t i=0;i<region_->sources.size();++i){const auto&s=region_->sources[i];
            if(s.stack_root&&host.Read(Add(stack_,s.word_from_stack,4))!=sources_[i].raw)Reject();
            if(s.nullable&&host.Read(Add(stack_,s.presence_word_from_stack,4))!=uint32_t(sources_[i].raw+uint32_t(s.bias)))Reject();
        }
    }
    uint32_t SourceExpected(size_t i,uint32_t iterations,int32_t offset=0)const{
        const auto&s=region_->sources[i];
        if(!sources_[i].span.bytes)return sources_[i].raw;
        return uint32_t(uint64_t(sources_[i].raw)+uint64_t(iterations)*s.stride+uint32_t(offset));
    }
    template<class Context,class Host>void CheckEntrySources(const Context&ctx,Host&host,uint32_t iterations)const{
        for(size_t i=0;i<region_->sources.size();++i){const auto&s=region_->sources[i];
            const auto raw=s.stack_root?host.Read(Add(stack_,s.word_from_stack,4)):Counter(ctx,s.register_index);
            if(raw!=SourceExpected(i,iterations))Reject();
        }
    }
    template<class Context,class Host>bool CallRootsMatch(const Context&ctx,Host&host,const NativePrimitiveCall&call)const{
        for(auto w:call.roots){const auto raw=w.register_index==UINT32_MAX?host.Read(Add(stack_,w.word_from_stack,4)):Counter(ctx,w.register_index);
            if(raw!=SourceExpected(w.source,vertices_,w.offset))return false;
        }return true;
    }
    template<class Context,class Host>void CheckCallRoots(const Context&ctx,Host&host,uint32_t candidates)const{
        for(size_t i=0;i<region_->schedules.size();++i)if(candidates&(1u<<i)){
            const auto&calls=region_->schedules[i].calls;
            if(position_>=calls.size()||!CallRootsMatch(ctx,host,calls[position_]))Reject();
        }
    }
    uint32_t TotalVertices()const{return region_->fixed_vertices?count_:count_*region_->vertices_per_iteration;}
    static bool Covers(NativeBatchSpan s,uint32_t a,uint32_t n){return n&&a>=s.address&&uint64_t(a)+n<=uint64_t(s.address)+s.bytes;}
    template<class Host>void CheckArena(Host&host)const{
        const auto a=host.Arena();if(a.cursor!=cursor_||a.read_cursor!=read_||a.threshold!=arena_.threshold||a.scratch!=arena_.scratch||a.scratch_bytes!=arena_.scratch_bytes||a.device!=arena_.device||a.device_bytes!=arena_.device_bytes)Reject();
    }
    template<class Context,class Host>uint32_t Source(const Context&ctx,Host&host)const{
        return region_->source_register==UINT32_MAX?host.Read(Add(stack_,region_->source_word_from_stack,4)):
            Add(Counter(ctx,region_->source_register),region_->source_bias,1);
    }
    template<class Context,class Host>void CheckBacking(const Context&ctx,Host&host,uint32_t call_candidates=0)const{
        if(!host.Ready(region_->primitive)||!host.Mapped(frame_.address,frame_.bytes)||!host.Mapped(cell_.address,cell_.bytes)||
           !host.Mapped(arena_.device,arena_.device_bytes)||!host.Mapped(arena_.scratch,arena_.scratch_bytes)||host.Read(cell_.address)!=arena_.device)Reject();
        if(count_&&!region_->fixed_vertices&&region_->sources.empty()&&(!host.Mapped(source_span_.address,source_span_.bytes)||Source(ctx,host)!=source_))Reject();
        if(region_->witnessed_sources){if(call_candidates)CheckCallRoots(ctx,host,call_candidates);else CheckEntrySources(ctx,host,vertices_);}
        else CheckSourceProgress(ctx,vertices_/region_->vertices_per_iteration);
        for(size_t i=0;i<region_->sources.size();++i)if(sources_[i].span.bytes&&!host.Mapped(sources_[i].span.address,sources_[i].span.bytes))Reject();
        CheckIndexedWords(host);
        if((region_->stack_count||region_->witnessed_sources)&&Count(ctx,host)!=count_-vertices_/region_->vertices_per_iteration)Reject();
        for(auto g:region_->globals)if(!host.Mapped(g.address,g.bytes))Reject();
    }
    template<class Host>void CheckPhysical(Host&host)const{
        // There are exactly three writable domains. Read-only inputs may overlap
        // each other,so avoid constructing/scanning their irrelevant pairings.
        auto normalize=[&](NativeBatchSpan span){
            auto at=Normalize64MiBAddressSpan(span.address,span.bytes,[&](uint32_t a){return host.Canonical(a);});
            if(!at)Reject();return NativeBatchSpan{*at,span.bytes};
        };
        std::array<NativeBatchSpan,3>writes={frame_,NativeBatchSpan{arena_.scratch,arena_.scratch_bytes},NativeBatchSpan{arena_.device,arena_.device_bytes}};
        for(auto&span:writes)span=normalize(span);
        for(size_t i=0;i<writes.size();++i)for(size_t j=0;j<i;++j)
            if(InlineOverlap(writes[i].address,writes[i].bytes,writes[j].address,writes[j].bytes))Reject();
        auto read=[&](NativeBatchSpan span){const auto input=normalize(span);
            for(auto output:writes)if(InlineOverlap(output.address,output.bytes,input.address,input.bytes))Reject();
        };
        read(cell_);
        if(count_&&!region_->fixed_vertices&&region_->sources.empty())read(source_span_);
        for(size_t i=0;i<region_->sources.size();++i)if(sources_[i].span.bytes)read(sources_[i].span);
        for(auto global:region_->globals)read({global.address,global.bytes});
    }
    template<class Host>void MergeFp(Host&host){if(fp_status_){host.MergeFpStatus(fp_status_);fp_status_=0;}}
public:
    template<class Context,class Host>NativePrimitiveTransaction(const Context&ctx,const NativePrimitiveRegion&r,Host&host):region_(&r),stack_(ctx.esp),count_(r.fixed_vertices?r.fixed_vertices:(r.stack_count?0:Counter(ctx,r.counter_register))){
        const bool multiple=!r.sources.empty();
        control_=host.FpControl()&~0x3fu;
        if(r.end<=r.begin||r.end-r.begin>4096||!r.primitive||r.primitive>10||(!r.fixed_vertices&&!multiple&&(r.stride<4||r.stride>4096||(r.stride&3)||r.fields.empty()))||
           r.fields.size()>kPrimitiveMaxFields||r.globals.size()>kPrimitiveMaxGlobals||r.schedules.empty()||r.schedules.size()>(r.witnessed_sources?kPrimitiveMaxWitnessSchedules:kPrimitiveMaxSchedules)||!r.valid_helpers||!r.valid_helpers()||
           ctx.df||(control_&0x1f80)!=0x1f80||!host.Ready(r.primitive)||host.VertexCount()!=0||count_>UINT32_MAX/256u)Reject();
        if(!r.vertices_per_iteration||r.vertices_per_iteration>kPrimitiveMaxCalls||
           (r.stack_count&&((!r.indexed_count&&r.counter_register!=UINT32_MAX)||(!multiple&&r.source_register==UINT32_MAX)||r.fixed_vertices))||
           (!r.stack_count&&!r.witnessed_sources&&r.count_word_from_stack))Reject();
        if(multiple&&(r.sources.size()<2||r.sources.size()>(r.witnessed_sources?kPrimitiveMaxWitnessSources:kPrimitiveMaxSources)||(!r.stack_count&&!r.witnessed_sources)||r.fixed_vertices||r.stride||
            r.source_register!=UINT32_MAX||r.source_word_from_stack||r.source_bias||!r.fields.empty()))Reject();
        if(r.fixed_vertices&&(multiple||r.vertices_per_iteration!=1||r.fixed_vertices>kPrimitiveMaxCalls||r.stride||r.counter_register!=UINT32_MAX||
            r.source_register!=UINT32_MAX||r.source_bias||r.source_word_from_stack||!r.fields.empty()))Reject();
        if(r.indexed_count&&(!multiple||!r.stack_count||!SavedSource(r.counter_register)||r.vertices_per_iteration!=1||Counter(ctx,r.counter_register)!=0))Reject();
        if(r.witnessed_sources&&(!multiple||r.stack_count||r.indexed_count||!SavedSource(r.counter_register)||r.vertices_per_iteration!=1||!count_))Reject();
        const bool register_root=r.source_register!=UINT32_MAX;
        if(register_root){if((r.source_register!=3&&r.source_register!=5&&r.source_register!=6&&r.source_register!=7)||
            r.source_register==r.counter_register||(!r.stack_count&&!count_)||r.source_bias<-4096||r.source_bias>4096)Reject();}
        else if(r.source_bias)Reject();
        frame_={Add(stack_,r.frame_begin,r.frame_bytes),r.frame_bytes};
        if(stack_<0x10000||!host.Mapped(frame_.address,frame_.bytes))Reject();
        if(r.stack_count||r.witnessed_sources){
            const auto at=Add(stack_,r.count_word_from_stack,4);if((at&3)||!Covers(frame_,at,4))Reject();
            const auto value=host.Read(at);if(!value||(r.witnessed_sources&&value!=count_))Reject();
            if(r.stack_count)count_=value;
        }
        if(uint64_t(count_)*(r.fixed_vertices?1u:r.vertices_per_iteration)>UINT32_MAX/256u)Reject();
        if(!r.fixed_vertices&&!register_root&&!multiple&&!Covers(frame_,Add(stack_,r.source_word_from_stack,4),4))Reject();
        const bool prepared_schedule=r.schedule_proof.Matches(r);
        uint32_t first=UINT32_MAX,last=0;
        if(prepared_schedule){first=r.schedule_proof.FirstField();last=r.schedule_proof.LastField();}
        else for(auto f:r.fields){if(!f.bytes||!f.alignment||(f.alignment&(f.alignment-1))||f.alignment>16||uint64_t(f.offset)+f.bytes>r.stride||r.stride%f.alignment)Reject();first=std::min(first,f.offset);last=std::max(last,f.offset+f.bytes);}
        if(count_&&!r.fixed_vertices&&!multiple){source_=Source(ctx,host);const uint64_t span=uint64_t(count_-1)*r.stride+last-first;if(span>UINT32_MAX)Reject();source_span_={Add(source_,first,uint32_t(span)),uint32_t(span)};
            if(prepared_schedule){if(!r.schedule_proof.SourceAligned(source_))Reject();}
            else for(auto f:r.fields)if(Add(source_,f.offset,f.bytes)%f.alignment)Reject();}
        size_t field_count=0;uint32_t seen=0,active_sources=0,required_sources=0;bool moving=false;
        auto frame_word=[&](int32_t offset){const auto at=Add(stack_,offset,4);if((at&3)||!Covers(frame_,at,4))Reject();return at;};
        for(size_t i=0;i<r.sources.size();++i){const auto&s=r.sources[i];
            if((s.stack_root?(s.register_index!=UINT32_MAX||s.bias!=0):(!SavedSource(s.register_index)||(seen&(1u<<s.register_index))))||s.bias<-4096||s.bias>4096||
                (!r.indexed_count&&!r.witnessed_sources&&(s.stack_root||s.nullable||s.word_from_stack||s.presence_word_from_stack))||
                ((r.indexed_count||r.witnessed_sources)&&!s.stack_root&&s.register_index==r.counter_register)||
                (!s.stack_root&&s.word_from_stack)||(!s.nullable&&s.presence_word_from_stack)||
                (s.stack_root&&s.nullable&&!s.presence_from_root&&s.word_from_stack!=s.presence_word_from_stack)||
                (s.presence_from_root&&(!r.witnessed_sources||!s.nullable||s.presence_word_from_stack))||
                (r.witnessed_sources&&s.nullable&&!s.presence_from_root)||
                (s.stride&&(s.stride<4||s.stride>4096||(s.stride&3)))||s.fields.empty()||
                s.fields.size()>kPrimitiveMaxFields-field_count)Reject();
            if(!s.stack_root)seen|=1u<<s.register_index;field_count+=s.fields.size();moving|=s.stride!=0;
            if(s.stack_root)frame_word(s.word_from_stack);
            if(s.nullable){if(!s.presence_from_root)frame_word(s.presence_word_from_stack);}else required_sources|=1u<<i;
            uint32_t first=UINT32_MAX,last=0;
            for(auto f:s.fields){if(!f.bytes||!f.alignment||(f.alignment&(f.alignment-1))||f.alignment>16||
                uint64_t(f.offset)+f.bytes>(s.stride?s.stride:4096)||s.stride%f.alignment)Reject();
                first=std::min(first,f.offset);last=std::max(last,f.offset+f.bytes);}
            const uint32_t raw=s.stack_root?host.Read(frame_word(s.word_from_stack)):Counter(ctx,s.register_index);
            const uint32_t presence=s.nullable?(s.presence_from_root?uint32_t(raw+uint32_t(s.bias)):host.Read(frame_word(s.presence_word_from_stack))):1;
            // Skipped sources have no mapped/read span. Indexed mode retains
            // its original unconditional saved advance;witnessed null roots stay fixed.
            if(s.nullable&&!presence){if(uint32_t(raw+uint32_t(s.bias))!=0)Reject();sources_[i]={raw,{}};continue;}
            const uint32_t root=Add(raw,s.bias,1);if(s.nullable&&presence!=root)Reject();active_sources|=1u<<i;
            const uint64_t span=uint64_t(count_-1)*s.stride+last-first;
            if(span>UINT32_MAX)Reject();
            sources_[i]={raw,{Add(root,first,uint32_t(span)),uint32_t(span)}};
            for(auto f:s.fields)if(Add(root,f.offset,f.bytes)%f.alignment)Reject();
        }
        if(multiple&&!moving)Reject();
        if(!prepared_schedule)for(auto g:r.globals)if(!g.bytes||!g.alignment||(g.alignment&(g.alignment-1))||g.alignment>16||!InlineSpan(g.address,g.bytes)||g.address%g.alignment)Reject();
        if(prepared_schedule&&!r.schedule_proof.StackValid(stack_))Reject();
        if(!prepared_schedule)for(size_t schedule_index=0;schedule_index<r.schedules.size();++schedule_index){const auto schedule=r.schedules[schedule_index];
            if(schedule.calls.size()<((r.fixed_vertices||r.indexed_count||r.witnessed_sources)?1u:2u)||schedule.calls.size()>kPrimitiveMaxCalls)Reject();unsigned positions=0;
            if(r.indexed_count||r.witnessed_sources){
                if((schedule.present_sources>>r.sources.size())||(schedule.present_sources&required_sources)!=required_sources)Reject();
                if(schedule.present_sources==active_sources)schedule_mask_|=1u<<schedule_index;
            }else if(schedule.present_sources!=UINT32_MAX)Reject();
            for(size_t i=0;i<schedule.calls.size();++i){auto call=schedule.calls[i];const unsigned kind=unsigned(call.kind);constexpr uint32_t args[]={12,20,20,8};
                if(kind>=4||call.slot>=16||!InlineSpan(call.refill_return_pc,1)||call.return_pc<r.begin+5||call.return_pc>r.end)Reject();
                const uint32_t saved=kind==3?8:4,at=Add(stack_,call.stack_offset,args[kind]+4);
                if(at<0x10000+saved+4||!Covers(frame_,at-saved-4,args[kind]+4+saved+4))Reject();
                if((r.stack_count||r.witnessed_sources)&&InlineOverlap(at-saved-4,args[kind]+4+saved+4,Add(stack_,r.count_word_from_stack,4),4))Reject();
                if(r.indexed_count||r.witnessed_sources)for(const auto&s:r.sources){
                    if(s.stack_root&&InlineOverlap(at-saved-4,args[kind]+4+saved+4,frame_word(s.word_from_stack),4))Reject();
                    if(s.nullable&&!s.presence_from_root&&InlineOverlap(at-saved-4,args[kind]+4+saved+4,frame_word(s.presence_word_from_stack),4))Reject();
                }
                if(r.witnessed_sources){
                    if(call.roots.size()!=r.sources.size())Reject();uint32_t roots=0;
                    for(auto w:call.roots){
                        if(w.source>=r.sources.size()||(roots&(1u<<w.source))||w.offset<-4096||w.offset>4096||
                           (!(schedule.present_sources&(1u<<w.source))&&w.offset))Reject();
                        roots|=1u<<w.source;
                        if(w.register_index==UINT32_MAX){const auto word=frame_word(w.word_from_stack);
                            if(InlineOverlap(at-saved-4,args[kind]+4+saved+4,word,4))Reject();
                        }else if(!SavedSource(w.register_index)||w.register_index==r.counter_register||w.word_from_stack)Reject();
                    }
                    if(roots!=(1u<<r.sources.size())-1)Reject();
                }else if(!call.roots.empty())Reject();
                if(call.slot==0){++positions;if(!r.fixed_vertices&&r.vertices_per_iteration==1&&i+1!=schedule.calls.size())Reject();}
            }if(positions!=(r.fixed_vertices?r.fixed_vertices:r.vertices_per_iteration)||schedule.calls.back().slot!=0)Reject();
        }
        if(r.indexed_count||r.witnessed_sources){if(!schedule_mask_)Reject();}else schedule_mask_=(1u<<r.schedules.size())-1;
        const auto device=host.Device();cell_=host.DeviceCell();arena_=host.Arena();cursor_=arena_.cursor;read_=arena_.read_cursor;
        if(cell_.bytes!=4||device.address!=arena_.device||device.bytes!=arena_.device_bytes||!InlineSpan(device.address,device.bytes)||!InlineSpan(cell_.address,4)||
           arena_.scratch_bytes<0x10000||(arena_.scratch_bytes&0xfff)||!InlineSpan(arena_.scratch,arena_.scratch_bytes)||
           cursor_<arena_.scratch||(cursor_&3)||(read_&3)||read_<arena_.scratch||read_>cursor_||uint64_t(cursor_)>uint64_t(arena_.scratch)+arena_.scratch_bytes||
           uint64_t(arena_.threshold)!=uint64_t(arena_.scratch)+arena_.scratch_bytes-0x1000)Reject();
        CheckBacking(ctx,host);CheckPhysical(host);mask_=schedule_mask_;
    }
private:
    template<int Known,bool Prepared=false,const NativePrimitiveCallProof*StaticProof=nullptr,class Context,class Host>void StoreImpl(Context&ctx,Host&host,VertexAttributeWriterKind dynamic_kind,const NativePrimitiveCallProof*proof=nullptr){
        const auto kind=Known<0?dynamic_kind:VertexAttributeWriterKind(Known);
        constexpr auto bound=[] {if constexpr(StaticProof!=nullptr)return StaticProof->region_;else return static_cast<const NativePrimitiveRegion*>(nullptr);}();
        // The immutable proof identifies this exact live transaction before
        // using any constant count/frame data. A foreign proof cannot add reads.
        if constexpr(bound!=nullptr)if(region_!=bound)Reject();
        const auto*r=bound?bound:region_;
        const auto current_count=[&] {
            if constexpr(bound!=nullptr){
                static_assert(!bound->indexed_count&&!bound->witnessed_sources&&bound->sources.empty());
                return bound->stack_count?host.Read(Add(stack_,bound->count_word_from_stack,4)):Counter(ctx,bound->counter_register);
            }else return Count(ctx,host);
        };

        if constexpr(StaticProof!=nullptr){static_assert(Prepared);proof=StaticProof;}

        // Reuse this checked snapshot for bit-only attribute conversion. Older
        // drain restores it; refill publishes pending status before Attributes.
        uint32_t incoming_fp;
        if constexpr(StaticProof!=nullptr){
            if constexpr(StaticProof->stable_fp_control_&&StaticProof->call_->slot!=0)incoming_fp=control_;
            else incoming_fp=host.FpControl();
        }else incoming_fp=host.FpControl();
        if(vertices_>=(r->fixed_vertices?count_:count_*r->vertices_per_iteration)||ctx.df||(!r->fixed_vertices&&current_count()!=count_-vertices_/r->vertices_per_iteration)||(incoming_fp&~0x3fu)!=control_)Reject();
        if(r->indexed_count||r->witnessed_sources)CheckIndexedWords(host);
        if(!r->witnessed_sources&&!position_&&!r->sources.empty())CheckSourceProgress(ctx,vertices_/r->vertices_per_iteration);
        const unsigned index=unsigned(kind);constexpr uint32_t args[]={12,20,20,8},packet[]={12,20,8,8};
        uint32_t next_mask=0,slot=0;const NativePrimitiveCall*selected=nullptr;
        if constexpr(Prepared){
            if(!proof||!proof->call_||proof->region_!=region_||position_>=proof->masks_.size())Reject();
            const auto&call=*proof->call_;next_mask=mask_&proof->masks_[position_];
            // Immutable preparation proves saved words and arguments lie in
            // the entry-validated frame. Check exact live stack before reads;
            // widened addition cannot wrap a corrupted stack into that frame.
            if(!next_mask||call.kind!=kind||int64_t(ctx.esp)!=int64_t(stack_)+call.stack_offset)Reject();
            const uint32_t return_pc=host.Read(ctx.esp);slot=host.Read(ctx.esp+4);
            if(kind==VertexAttributeWriterKind::Float4&&slot==UINT32_MAX)slot=0;
            if(call.slot!=slot||call.return_pc!=return_pc)Reject();
            selected=&call;
        }else{
        if(index>=4||ctx.esp<0x10000+(index==3?8:4)+4||!Covers(frame_,ctx.esp,4+args[index]))Reject();
        const uint32_t return_pc=host.Read(ctx.esp);slot=host.Read(ctx.esp+4);
        if(kind==VertexAttributeWriterKind::Float4&&slot==UINT32_MAX)slot=0;
        for(size_t i=0;i<r->schedules.size();++i)if(mask_&(1u<<i)){
            auto schedule=r->schedules[i];if(position_>=schedule.calls.size())continue;const auto&call=schedule.calls[position_];
            if(call.kind==kind&&call.slot==slot&&call.return_pc==return_pc&&ctx.esp==Add(stack_,call.stack_offset,4)&&
                (!r->witnessed_sources||CallRootsMatch(ctx,host,call))){
                if(selected&&selected->refill_return_pc!=call.refill_return_pc)Reject();selected=&call;next_mask|=1u<<i;
            }
        }if(!selected)Reject();}CheckArena(host);
        if(first_&&read_!=cursor_){
            // Moving a decoder stop earlier would let native attributes pass a
            // malformed older prefix that originally discarded them. Validate
            // complete queue framing before releasing backing or any effects.
            if(!host.QueuedPrefixComplete(read_,cursor_))Reject();
            host.SuspendBacking();try{fp_status_|=host.Drain(cursor_)&0x3fu;}catch(...){host.ResumeBacking();throw;}
            host.ResumeBacking();read_=cursor_;CheckBacking(ctx,host,next_mask);CheckPhysical(host);CheckArena(host);
            if(host.VertexCount()!=0)Reject();
        }
        const bool rewind=cursor_>=arena_.threshold;const uint32_t begin=rewind?arena_.scratch:cursor_;
        if(uint64_t(begin)+packet[index]>uint64_t(arena_.scratch)+arena_.scratch_bytes)Reject();
        const uint32_t x=host.Read(ctx.esp+8),y=args[index]>8?host.Read(ctx.esp+12):0,z=args[index]>12?host.Read(ctx.esp+16):0,v=args[index]>16?host.Read(ctx.esp+20):0;
        host.Write(ctx.esp-4,ctx.esi);if(index==3)host.Write(ctx.esp-8,ctx.edi);
        if(rewind){host.Write(ctx.esp-(index==3?8:4)-4,selected->refill_return_pc);incoming_fp|=fp_status_;MergeFp(host);host.Rewind(begin,arena_.threshold);}
        // Native byte conversion runs earlier than the original queued parser.
        // Host restores incoming FP status and returns newly raised sticky bits;
        // publish them only at the original refill/final-drain boundary.
        if constexpr(Known>=0)fp_status_|=host.template AttributesKnown<VertexAttributeWriterKind(Known)>(slot,std::array<uint32_t,4>{x,y,z,v},incoming_fp)&0x3fu;
        else fp_status_|=host.Attributes(kind,slot,std::array<uint32_t,4>{x,y,z,v},incoming_fp)&0x3fu;
        if(index==0){ctx.ecx=x;ctx.edx=y;}
        else if(index==1){ctx.ecx=z;ctx.edx=v;}
        else if(index==2){ctx.ecx=(x&255)|((y&255)<<8)|((z&255)<<16)|((v&255)<<24);ctx.edx=x&255;}
        else{ctx.ecx=x&0xff00ff00;ctx.edx=(x&0xff00ff00)|((x&255)<<16)|((x>>16)&255);}
        cursor_=begin+packet[index];read_=cursor_;host.Publish(cursor_);ctx.eax=cursor_;ctx.esp+=4+args[index];first_=false;
        ++position_;mask_=next_mask;if(slot==0){++vertices_;if(!r->fixed_vertices&&vertices_%r->vertices_per_iteration==0){position_=0;mask_=schedule_mask_;}}
    }
public:
    template<class Context,class Host>void Store(Context&ctx,Host&host,VertexAttributeWriterKind kind){StoreImpl<-1>(ctx,host,kind);}
    template<VertexAttributeWriterKind Known,class Context,class Host>void StoreKnown(Context&ctx,Host&host){static_assert(unsigned(Known)<4);StoreImpl<int(Known)>(ctx,host,Known);}
    template<VertexAttributeWriterKind Known,class Context,class Host>void StorePreparedKnown(Context&ctx,Host&host,const NativePrimitiveCallProof&proof){static_assert(unsigned(Known)<4);StoreImpl<int(Known),true>(ctx,host,Known,&proof);}
    template<VertexAttributeWriterKind Known,const NativePrimitiveCallProof&Proof,class Context,class Host>void StoreStatic(Context&ctx,Host&host){
        static_assert(unsigned(Known)<4&&Proof.region_&&Proof.call_&&Proof.call_->kind==Known,"Invalid immutable native writer proof");
        StoreImpl<int(Known),true,&Proof>(ctx,host,Known,&Proof);
    }
    template<class Context,class Host>void Complete(const Context&ctx,Host&host){
        bool finished=position_==0;
        if(region_->fixed_vertices){finished=false;for(size_t i=0;i<region_->schedules.size();++i)if((mask_&(1u<<i))&&position_==region_->schedules[i].calls.size())finished=true;}
        if(ctx.esp!=stack_||ctx.df||(host.FpControl()&~0x3fu)!=control_||(!region_->fixed_vertices&&Count(ctx,host))||vertices_!=TotalVertices()||!finished||!host.Ready(region_->primitive)||host.VertexCount()!=TotalVertices())Reject();
        CheckIndexedWords(host);if(region_->witnessed_sources)CheckEntrySources(ctx,host,count_);else CheckSourceProgress(ctx,count_);CheckArena(host);MergeFp(host);
    }
    uint32_t CompletedVertices()const{return vertices_;}
    uint32_t PlannedVertices()const{return TotalVertices();}
};
} // namespace temp_recomp
