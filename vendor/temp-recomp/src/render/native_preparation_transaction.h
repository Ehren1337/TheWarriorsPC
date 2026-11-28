// Native transaction for an automatically proven original preparation region.
// Caller holds graphics serialization and a checked backing lease. No allocation.
#pragma once
#include "native_preparation_domains.h"
#include <stdexcept>
#include <type_traits>
namespace temp_recomp {
struct NativePreparationUpload {uint32_t return_pc,first,words;int32_t source_root;int64_t source_offset;int64_t stack_offset;};
struct NativePreparationAlignment {int32_t root;int64_t offset;uint32_t bytes,alignment;};
struct NativePreparationRegion {
    uint32_t begin,end,writer,refill_return_pc;
    std::span<const NativePreparationDomain>domains;
    std::span<const NativePreparationUpload>uploads;
    std::span<const NativePreparationAlignment>alignments;
    bool(*valid_helpers)();
private:
    struct Identity {
        uint32_t begin,end,writer,refill;
        std::span<const NativePreparationDomain>domains;
        std::span<const NativePreparationUpload>uploads;
        std::span<const NativePreparationAlignment>alignments;
        bool(*helpers)();
    } identity_{};
    bool prepared_=false;
    constexpr bool Covers(int32_t root,int64_t offset,uint32_t bytes,uint8_t access)const {
        for(auto d:domains)if(d.root==root&&(d.access&access)==access&&d.offset<=offset&&
            offset+bytes<=d.offset+d.bytes)return true;
        return false;
    }
    constexpr void Prepare(){
        if(end<=begin||end-begin>4096||!writer||!refill_return_pc||uploads.empty()||uploads.size()>8||
           domains.empty()||domains.size()>16||alignments.size()>64||!valid_helpers)return;
        unsigned reads=0,writes=0;
        for(auto d:domains){
            if(d.root< -1||d.root>=8||!d.bytes||!d.access||d.access>3||d.offset< -int64_t(UINT32_MAX)||d.offset>UINT32_MAX)return;
            if(d.access&2)++writes;else ++reads;
        }
        if(reads>8||writes>8)return;
        for(auto a:alignments)if(a.root< -1||a.root>=8||!a.bytes||a.offset< -int64_t(UINT32_MAX)||a.offset>UINT32_MAX||
            !a.alignment||(a.alignment&(a.alignment-1))||a.alignment>16)return;
        for(auto u:uploads){
            if(!u.words||(u.words&3)||u.words>124||u.return_pc<uint64_t(begin)+5||u.return_pc>end||
               u.source_root< -1||u.source_root>=8||u.source_offset< -int64_t(UINT32_MAX)||u.source_offset>UINT32_MAX||
               u.stack_offset< -int64_t(UINT32_MAX)||u.stack_offset>UINT32_MAX||
               !Covers(u.source_root,u.source_offset,u.words*4,1)||!Covers(4,u.stack_offset-16,28,2))return;
        }
        identity_={begin,end,writer,refill_return_pc,domains,uploads,alignments,valid_helpers};prepared_=true;
    }
public:
    constexpr NativePreparationRegion()=default;
    constexpr NativePreparationRegion(uint32_t b,uint32_t e,uint32_t w,uint32_t refill,
        std::span<const NativePreparationDomain>d,std::span<const NativePreparationUpload>u,
        std::span<const NativePreparationAlignment>a,bool(*helpers)()):
        begin(b),end(e),writer(w),refill_return_pc(refill),domains(d),uploads(u),alignments(a),valid_helpers(helpers){
        if(std::is_constant_evaluated())Prepare();
    }
    constexpr bool Prepared()const {
        const auto&i=identity_;
        return prepared_&&begin==i.begin&&end==i.end&&writer==i.writer&&refill_return_pc==i.refill&&
            domains.data()==i.domains.data()&&domains.size()==i.domains.size()&&
            uploads.data()==i.uploads.data()&&uploads.size()==i.uploads.size()&&
            alignments.data()==i.alignments.data()&&alignments.size()==i.alignments.size()&&valid_helpers==i.helpers;
    }
};
class NativePreparationTransaction {
    const NativePreparationRegion*region_;std::array<uint32_t,8>roots_;
    NativeConstantBatchArena arena_{};NativeConstantBatchPlan<8>plan_{};uint32_t index_=0;
    struct ResolvedUpload{uint32_t source,stack;};std::array<ResolvedUpload,8>resolved_{};
    [[noreturn]]static void Reject(){throw std::runtime_error("Native preparation contract rejected; original graphics writer disabled");}
    uint32_t Address(int32_t root,int64_t offset,uint32_t bytes)const {
        if(root< -1||root>=8||!bytes||offset< -int64_t(UINT32_MAX)||offset>UINT32_MAX)Reject();
        const int64_t address=(root==-1?0:roots_[root])+offset;
        if(address<0||address>UINT32_MAX||!InlineSpan(uint32_t(address),bytes))Reject();return uint32_t(address);
    }
    template<class Host>void CheckBacking(Host&host,const NativePreparationDomains&spans)const {
        if(!host.Ready()||!host.Mapped(arena_.device,arena_.device_bytes)||!host.Mapped(arena_.scratch,arena_.scratch_bytes))Reject();
        for(auto ranges:{spans.Reads(),spans.Writes()})for(auto p:ranges)if(!host.Mapped(p.address,p.bytes))Reject();
        for(auto a:region_->alignments){if(!a.alignment||(a.alignment&(a.alignment-1))||a.alignment>16||
            Address(a.root,a.offset,a.bytes)%a.alignment)Reject();}
    }
    template<class Host>void CheckArena(Host&host,uint32_t cursor,uint32_t read)const {
        const auto a=host.Arena();if(a.cursor!=cursor||a.read_cursor!=read||a.threshold!=arena_.threshold||a.scratch!=arena_.scratch||
            a.scratch_bytes!=arena_.scratch_bytes||a.device!=arena_.device||a.device_bytes!=arena_.device_bytes)Reject();
    }
    template<size_t N,class Host>bool Plan(Host&host,const NativePreparationDomains&domains){
        std::array<uint32_t,N>sizes;for(size_t i=0;i<N;++i)sizes[i]=12+region_->uploads[i].words*4;
        auto p=PlanNativeConstantBatch(arena_,sizes,domains.Reads(),domains.Writes(),[&](uint32_t a){return host.Canonical(a);});
        if(!p)return false;plan_.threshold=p->threshold;for(size_t i=0;i<N;++i)plan_.extents[i]=p->extents[i];return true;
    }
public:
    template<class Context,class Host>NativePreparationTransaction(const Context&ctx,const NativePreparationRegion&r,Host&host):region_(&r),
        roots_{ctx.eax,ctx.ecx,ctx.edx,ctx.ebx,ctx.esp,ctx.ebp,ctx.esi,ctx.edi}{
        const bool prepared=r.Prepared();
        if((!prepared&&(r.end<=r.begin||r.end-r.begin>4096||!r.writer||!r.refill_return_pc||r.uploads.empty()||r.uploads.size()>8||
           r.alignments.size()>64||!r.valid_helpers))||!r.valid_helpers()||ctx.df||(host.FpControl()&0x1f80)!=0x1f80||!host.Ready())Reject();
        const auto device=host.Device();if(!host.Mapped(device.address,device.bytes))Reject();arena_=host.Arena();
        if(arena_.device!=device.address||arena_.device_bytes!=device.bytes)Reject();
        auto domains=ResolveNativePreparationDomains(roots_,r.domains);if(!domains)Reject();CheckBacking(host,*domains);
        for(size_t i=0;i<r.uploads.size();++i){auto u=r.uploads[i];
            if((!prepared&&(!u.words||(u.words&3)||u.words>124||u.return_pc<r.begin+5||u.return_pc>r.end))||
               u.first>=host.VectorCount()||u.words>4*(host.VectorCount()-u.first))Reject();
            const uint32_t source=Address(u.source_root,u.source_offset,u.words*4),stack=Address(4,u.stack_offset,12);
            if(stack<0x10010||(!prepared&&(!domains->Covers(source,u.words*4,1)||!domains->Covers(stack-16,28,2))))Reject();
            resolved_[i]={source,stack};
        }
        bool valid=false;switch(r.uploads.size()){
        case 1:valid=Plan<1>(host,*domains);break;case 2:valid=Plan<2>(host,*domains);break;
        case 3:valid=Plan<3>(host,*domains);break;case 4:valid=Plan<4>(host,*domains);break;
        case 5:valid=Plan<5>(host,*domains);break;case 6:valid=Plan<6>(host,*domains);break;
        case 7:valid=Plan<7>(host,*domains);break;case 8:valid=Plan<8>(host,*domains);break;
        }if(!valid)Reject();
    }
    template<class Context,class Host>void Store(Context&ctx,Host&host){
        if(index_>=region_->uploads.size())Reject();const auto u=region_->uploads[index_];const auto e=plan_.extents[index_];
        const uint32_t stack=resolved_[index_].stack,source=resolved_[index_].source;
        if(ctx.df||ctx.esp!=stack||ctx.eax!=u.words||host.Read(stack)!=u.return_pc||host.Read(stack+4)+96!=u.first||host.Read(stack+8)!=source)Reject();
        const uint32_t cursor=index_?plan_.extents[index_-1].end:arena_.cursor;
        CheckArena(host,cursor,index_?cursor:arena_.read_cursor);
        if(index_==0&&arena_.read_cursor!=arena_.cursor){
            // Preserve the original first-upload drain AFTER preceding math.
            // A backend drain cannot wait while holding the allocator lock.
            host.SuspendBacking();try{host.Drain(arena_.cursor);}catch(...){host.ResumeBacking();throw;}
            host.ResumeBacking();auto domains=ResolveNativePreparationDomains(roots_,region_->domains);if(!domains)Reject();CheckBacking(host,*domains);CheckArena(host,arena_.cursor,arena_.cursor);
        }
        host.Write(stack-4,ctx.ebx);host.Write(stack-8,ctx.esi);host.Write(stack-12,ctx.edi);
        if(e.rewind){host.Write(stack-16,region_->refill_return_pc);host.Rewind(e.begin,plan_.threshold);}
        host.Constants(u.first,u.words,source);host.Publish(e.end);
        ctx.eax=e.begin+12;ctx.ecx=0;ctx.edx=e.end;ctx.esp+=4;++index_;
    }
    void Complete()const {if(index_!=region_->uploads.size())Reject();}
    bool NeedsPendingDrain()const{return index_==0&&arena_.read_cursor!=arena_.cursor;}
    uint32_t Count()const{return index_;}
    auto ReservedExtents()const{return std::span(plan_.extents.data(),region_->uploads.size());}
};
} // namespace temp_recomp
