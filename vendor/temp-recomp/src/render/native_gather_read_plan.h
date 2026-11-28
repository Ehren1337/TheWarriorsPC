// Borrowed per-vertex gather read domains. No vertex/index/image copies or heap.
// Caller holds mapping/backing ownership except during an explicit drain, then
// calls Revalidate before continuing original CPU reads. Logical input lifetime
// and concurrent-write synchronization remain the caller's responsibility.
#pragma once
#include "native_constant_batch_plan.h"
#include <algorithm>
#include <array>
#include <span>
#include <stdexcept>
#include <type_traits>
namespace temp_recomp {
struct NativeGatherBinding {bool frame=true;int32_t word=0;uint32_t reg=UINT32_MAX;bool operator==(const NativeGatherBinding&)const=default;};
enum class NativeGatherIndexKind : uint32_t {None,Iteration,Indirect16};
struct NativeGatherIndex {NativeGatherIndexKind kind=NativeGatherIndexKind::None;NativeGatherBinding table;uint32_t scale=0;int32_t stride_word=INT32_MIN;};
struct NativeGatherRead {NativeGatherBinding binding;NativeGatherIndex index;int32_t offset;uint32_t bytes,alignment;bool index_read=false;};
struct NativeGatherCondition {NativeGatherBinding binding;uint32_t bytes;bool nonzero;};
struct NativeGatherWitness {uint32_t pc,reg;NativeGatherIndex index;};
struct NativeGatherReadPath {std::span<const NativeGatherCondition>conditions;std::span<const NativeGatherRead>reads;NativeGatherWitness checkpoint;};
struct NativeGatherReadRegion {
    uint32_t begin,end,counter_register;int32_t count_word,frame_begin;uint32_t frame_bytes;
    uint32_t entry_reload_register=UINT32_MAX;int32_t entry_reload_word=0;
    std::span<const int32_t>immutable_words;
    std::span<const NativeGatherReadPath>paths;
    // Constant and helper-code spans;the main body is added automatically.
    std::span<const NativeBatchSpan>readonly;
    bool(*valid_code)();
};
// Compile only the immutable branch-selection structure. Live frame values
// and saved registers are evaluated anew for each admitted primitive.
class NativeGatherPathSelection {
    struct Selector {uint8_t source=0,shift=0;bool byte=false;constexpr bool operator==(const Selector&)const=default;};
    std::array<Selector,8>selectors_{};
    std::array<uint8_t,256>paths_{};
    std::span<const int32_t>words_{};
    std::span<const NativeGatherReadPath>source_paths_{};
    uint32_t counter_=0;uint8_t count_=0;bool ready_=false;
    static constexpr bool Saved(uint32_t n){return n==3||n==5||n==6||n==7;}
public:
    constexpr NativeGatherPathSelection()=default;
    constexpr explicit NativeGatherPathSelection(const NativeGatherReadRegion&r){
        // Runtime/writable descriptors always use the full existing evaluator.
        if(!std::is_constant_evaluated()||r.immutable_words.empty()||r.immutable_words.size()>16||r.paths.empty()||r.paths.size()>128)return;
        std::array<uint8_t,128>masks{},values{};std::array<bool,128>unreachable{};
        for(size_t p=0;p<r.paths.size();++p){const auto&path=r.paths[p];
            if(path.conditions.size()>8||path.reads.empty()||path.reads.size()>64)return;
            for(auto c:path.conditions){Selector selector;
                if(c.bytes!=1&&c.bytes!=4)return;
                if(c.binding.frame){
                    if(c.binding.reg!=UINT32_MAX||(c.bytes==4&&(c.binding.word&3)))return;
                    const int32_t offset=c.binding.word&~3;size_t n=0;
                    for(;n<r.immutable_words.size();++n)if(r.immutable_words[n]==offset)break;
                    if(n==r.immutable_words.size())return;
                    selector={uint8_t(n),uint8_t(8*(c.binding.word&3)),c.bytes==1};
                }else{
                    if(c.bytes!=4||c.binding.word||!Saved(c.binding.reg)||c.binding.reg==r.counter_register)return;
                    selector={uint8_t(16+c.binding.reg),0,false};
                }
                unsigned bit=0;for(;bit<count_;++bit)if(selectors_[bit]==selector)break;
                if(bit==count_){if(count_==selectors_.size())return;selectors_[count_++]=selector;}
                const uint8_t mask=uint8_t(1u<<bit);
                // Contradictory duplicate tests make this path unreachable.
                if((masks[p]&mask)&&bool(values[p]&mask)!=c.nonzero)unreachable[p]=true;
                masks[p]|=mask;if(c.nonzero)values[p]|=mask;
            }
        }
        paths_.fill(255);
        // Populate only the combinations each path can match. Fully specified
        // layouts cost one entry each rather than scanning every layout for
        // each combination during constant evaluation.
        for(size_t p=0;p<r.paths.size();++p){
            if(unreachable[p])continue;
            const unsigned free=((1u<<count_)-1)&~unsigned(masks[p]);unsigned subset=free;
            for(;;){auto&selected=paths_[values[p]|subset];selected=selected==255?uint8_t(p):254;
                if(!subset)break;subset=(subset-1)&free;
            }
        }
        words_=r.immutable_words;source_paths_=r.paths;counter_=r.counter_register;ready_=true;
    }
    constexpr bool Matches(const NativeGatherReadRegion&r)const{
        return ready_&&r.counter_register==counter_&&r.immutable_words.data()==words_.data()&&r.immutable_words.size()==words_.size()&&
            r.paths.data()==source_paths_.data()&&r.paths.size()==source_paths_.size();
    }
    uint32_t Choose(const std::array<uint32_t,16>&words,const std::array<uint32_t,8>&registers)const{
        unsigned combination=0;
        for(unsigned n=0;n<count_;++n){const auto s=selectors_[n];
            uint32_t value=s.source<16?words[s.source]:registers[s.source-16];
            if(s.byte)value=(value>>s.shift)&255u;
            if(value)combination|=1u<<n;
        }
        return paths_[combination];
    }
};
class NativeGatherReadPlan {
    static constexpr size_t kWords=16,kRows=8;
    const NativeGatherReadRegion*region_;const NativeGatherReadPath*path_=nullptr;
    const int32_t*immutable_offsets_=nullptr;
    uint32_t stack_,count_=0,completed_=0,selected_=0,register_mask_=0;
    NativeBatchSpan frame_{},indices_{};
    std::array<uint32_t,kWords>words_{};std::array<uint32_t,8>registers_{};
    struct Row {NativeGatherBinding binding;NativeBatchSpan span;};
    std::array<Row,kRows>rows_{};size_t row_count_=0;bool row_ready_=false;uint8_t immutable_word_count_=0;
    // Recipes contain only arithmetic over the admission snapshots. They own
    // no source data; InputsStable still verifies live words and registers.
    struct RowRecipe {int64_t base;uint32_t scale,bytes,alignment;uint8_t row;};
    std::array<RowRecipe,64>recipes_;
    uint32_t recipe_count_=0,recipe_rows_=0;
    // A cache is usable only while a host explicitly certifies one uninterrupted
    // mapping/backing lease. Borrowed descriptor values still match on each use.
    struct MappingStamp{const void*owner=nullptr;uint64_t revision=0;};
    mutable MappingStamp physical_stamp_{};
    mutable NativeBatchSpan physical_body_{};
    mutable std::array<NativeBatchSpan,24>physical_domains_;
    mutable std::array<NativeBatchSpan,5>physical_writes_;
    mutable uint8_t physical_readonly_=0,physical_controls_=0,physical_write_count_=0;
    mutable bool physical_ready_=false;
    template<class Host>static MappingStamp MappingLease(Host&host){
        if constexpr(requires{host.StableMappingLease();}){
            const auto stamp=host.StableMappingLease();return {stamp.first,stamp.second};
        }else return {};
    }
    template<class Host>bool PhysicalReusable(const NativeGatherReadRegion&shape,Host&host)const{
        const auto stamp=MappingLease(host);
        if(!physical_ready_||!stamp.owner||!stamp.revision||stamp.owner!=physical_stamp_.owner||stamp.revision!=physical_stamp_.revision||
           shape.begin!=physical_body_.address||shape.end!=uint64_t(physical_body_.address)+physical_body_.bytes||
           shape.readonly.size()!=physical_readonly_||controls_.size()!=physical_controls_||writes_.size()!=physical_write_count_)return false;
        size_t at=0;
        auto same=[&](NativeBatchSpan span){const auto old=physical_domains_[at++];return span.address==old.address&&span.bytes==old.bytes;};
        for(auto span:shape.readonly)if(!same(span))return false;
        for(auto span:controls_)if(!same(span))return false;
        for(auto span:writes_)if(!same(span))return false;
        return true;
    }
    void PrepareRows(){
        for(auto read:path_->reads){if(read.index_read)continue;
            size_t row=0;for(;row<recipe_rows_;++row)if(rows_[row].binding==read.binding)break;
            if(row==recipe_rows_){if(row==kRows)Reject();rows_[recipe_rows_++].binding=read.binding;}
            const uint32_t scale=read.index.kind==NativeGatherIndexKind::None?0:
                read.index.scale*(read.index.stride_word==INT32_MIN?1:Word(read.index.stride_word));
            RowRecipe recipe{int64_t(Binding(read.binding))+read.offset,scale,read.bytes,read.alignment,uint8_t(row)};
            // Unit-alignment fields with the same affine address formula can
            // share the exact enclosing row span already used for mapping.
            bool merged=false;
            if(recipe.alignment==1)for(size_t i=0;i<recipe_count_;++i){auto&prior=recipes_[i];
                if(prior.row!=row||prior.scale!=scale||prior.alignment!=1)continue;
                const auto low=std::min(prior.base,recipe.base),high=std::max(prior.base+prior.bytes,recipe.base+recipe.bytes);
                if(uint64_t(high-low)>UINT32_MAX)continue;
                prior.base=low;prior.bytes=uint32_t(high-low);merged=true;break;
            }
            if(!merged)recipes_[recipe_count_++]=recipe;
        }
    }
    // Descriptors are borrowed for the whole scope, not just construction.
    std::span<const NativeBatchSpan>writes_,controls_;
    [[noreturn]]static void Reject(){throw std::runtime_error("Native gather read contract rejected");}
    static constexpr bool Saved(uint32_t n){return n==3||n==5||n==6||n==7;}
    template<class Context>static uint32_t Reg(const Context&c,uint32_t r){switch(r){
        case 0:return c.eax;case 1:return c.ecx;case 2:return c.edx;case 3:return c.ebx;
        case 5:return c.ebp;case 6:return c.esi;case 7:return c.edi;default:Reject();}}
    static uint32_t Add(uint32_t base,int64_t offset,uint32_t bytes){
        const int64_t at=int64_t(base)+offset;if(at<0||at>UINT32_MAX||!InlineSpan(uint32_t(at),bytes))Reject();return uint32_t(at);
    }
    static bool Covers(NativeBatchSpan s,uint32_t at,uint32_t bytes){return bytes&&at>=s.address&&uint64_t(at)+bytes<=uint64_t(s.address)+s.bytes;}
    uint32_t Word(int32_t offset)const{
        for(size_t n=0;n<region_->immutable_words.size();++n)if(region_->immutable_words[n]==offset)return words_[n];Reject();
    }
    uint32_t Binding(NativeGatherBinding b)const{
        if(b.frame){if(b.reg!=UINT32_MAX||(b.word&3))Reject();return Word(b.word);}
        if(b.word||!Saved(b.reg)||b.reg==region_->counter_register)Reject();return registers_[b.reg];
    }
    void Use(NativeGatherBinding b){(void)Binding(b);if(!b.frame)register_mask_|=1u<<b.reg;}
    uint32_t ConditionValue(NativeGatherCondition c)const{
        if(c.bytes!=1&&c.bytes!=4)Reject();
        if(c.binding.frame){if(c.binding.reg!=UINT32_MAX||(c.bytes==4&&(c.binding.word&3)))Reject();
            return (Word(c.binding.word&~3)>>(8*(c.binding.word&3)))&(c.bytes==1?255u:UINT32_MAX);
        }
        if(c.bytes!=4)Reject();return Binding(c.binding);
    }
    static bool SameSelection(const NativeGatherIndex&a,const NativeGatherIndex&b){return a.kind==b.kind&&(a.kind!=NativeGatherIndexKind::Indirect16||a.table==b.table);}
    void ValidateIndex(const NativeGatherIndex&ix,bool none_ok)const{
        if(ix.kind==NativeGatherIndexKind::None){if(!none_ok||ix.scale||ix.stride_word!=INT32_MIN)Reject();return;}
        if(ix.kind!=NativeGatherIndexKind::Iteration&&ix.kind!=NativeGatherIndexKind::Indirect16)Reject();
        if(!ix.scale||ix.scale>4096)Reject();
        if(ix.stride_word!=INT32_MIN){const uint32_t stride=Word(ix.stride_word);if(!stride||uint64_t(stride)*ix.scale>4096)Reject();}
        if(ix.kind==NativeGatherIndexKind::Indirect16)(void)Binding(ix.table);
    }
    uint64_t Offset(const NativeGatherIndex&ix)const{
        if(ix.kind==NativeGatherIndexKind::None)return 0;
        uint64_t at=ix.kind==NativeGatherIndexKind::Iteration?completed_:selected_;
        at*=ix.scale;if(ix.stride_word!=INT32_MIN)at*=Word(ix.stride_word);return at;
    }
    // reusable is a same-operation fact from Stable,never retained across calls.
    // Pure mapping/canonical queries cannot release ownership or edit descriptors.
    template<const NativeGatherReadRegion*Fixed,class Host>void PhysicalImpl(Host&host,bool reusable)const{
        if constexpr(Fixed!=nullptr)if(region_!=Fixed)Reject();
        const auto&shape=[&]()->const NativeGatherReadRegion&{if constexpr(Fixed!=nullptr)return*Fixed;else return*region_;}();
        auto canonical=[&](NativeBatchSpan s){
            if(!InlineSpan(s.address,s.bytes))Reject();
            auto p=Normalize64MiBAddressSpan(s.address,s.bytes,[&](uint32_t a){return host.Canonical(a);});if(!p)Reject();return NativeBatchSpan{*p,s.bytes};
        };
        if(controls_.size()>4||shape.readonly.size()>16||writes_.size()>4||row_count_>kRows)Reject();
        if(reusable){
            // Only the selected input rows can change under this same lease.
            // Every row is still mapped and normalized anew before any CPU read.
            for(size_t row=0;row<row_count_;++row){const auto read=canonical(rows_[row].span);
                for(size_t n=0;n<=writes_.size();++n)if(InlineOverlap(physical_writes_[n].address,physical_writes_[n].bytes,read.address,read.bytes))Reject();
            }
            return;
        }
        physical_ready_=false;
        // Normalize all domains again after ownership or borrowed shape changes.
        std::array<NativeBatchSpan,30>reads;
        size_t read_count=0;
        reads[read_count++]=canonical({shape.begin,shape.end-shape.begin});
        if(indices_.bytes)reads[read_count++]=canonical(indices_);
        for(auto c:controls_)reads[read_count++]=canonical(c);
        for(auto c:shape.readonly)reads[read_count++]=canonical(c);
        for(size_t n=0;n<row_count_;++n)reads[read_count++]=canonical(rows_[n].span);
        std::array<NativeBatchSpan,5>writes;
        writes[0]=canonical(frame_);
        for(size_t n=0;n<writes_.size();++n)writes[n+1]=canonical(writes_[n]);
        auto separate=[&](NativeBatchSpan a,NativeBatchSpan b){if(InlineOverlap(a.address,a.bytes,b.address,b.bytes))Reject();};
        for(size_t n=0;n<=writes_.size();++n){
            for(size_t r=0;r<read_count;++r)separate(writes[n],reads[r]);
            for(size_t m=0;m<n;++m)separate(writes[m],writes[n]);
        }
        const auto stamp=MappingLease(host);
        if(stamp.owner&&stamp.revision){
            physical_body_={shape.begin,shape.end-shape.begin};size_t at=0;
            for(auto span:shape.readonly)physical_domains_[at++]=span;
            for(auto span:controls_)physical_domains_[at++]=span;
            for(auto span:writes_)physical_domains_[at++]=span;
            for(size_t n=0;n<=writes_.size();++n)physical_writes_[n]=writes[n];
            physical_readonly_=uint8_t(shape.readonly.size());physical_controls_=uint8_t(controls_.size());physical_write_count_=uint8_t(writes_.size());
            physical_stamp_=stamp;physical_ready_=true;
        }
    }
    template<class Host>void Physical(Host&host)const{PhysicalImpl<nullptr>(host,PhysicalReusable(*region_,host));}
    template<class Context,class Host>void InputsStable(const Context&ctx,Host&host)const{
        if(ctx.df||!region_->valid_code()||!host.Mapped(frame_.address,frame_.bytes))Reject();
        if(immutable_offsets_&&immutable_offsets_==region_->immutable_words.data()&&immutable_word_count_==region_->immutable_words.size()){
            // These exact constexpr offsets were bounds-checked at admission.
            // Stack and offsets cannot change;live values still read every time.
            for(size_t n=0;n<region_->immutable_words.size();++n)
                if(host.Read(uint32_t(int64_t(stack_)+region_->immutable_words[n]))!=words_[n])Reject();
        }else for(size_t n=0;n<region_->immutable_words.size();++n)if(host.Read(Add(stack_,region_->immutable_words[n],4))!=words_[n])Reject();
        for(unsigned r:{3u,5u,6u,7u})if((register_mask_&(1u<<r))&&Reg(ctx,r)!=registers_[r])Reject();
    }
    template<class Host>void RowsMapped(Host&host)const{
        for(size_t n=0;n<row_count_;++n)if(!host.Mapped(rows_[n].span.address,rows_[n].span.bytes))Reject();
    }
    template<class Context,class Host>bool Stable(const Context&ctx,Host&host)const{
        InputsStable(ctx,host);
        const bool reusable=PhysicalReusable(*region_,host);
        if(!reusable){
            if(!host.Mapped(region_->begin,region_->end-region_->begin))Reject();
            for(auto c:region_->readonly)if(!host.Mapped(c.address,c.bytes))Reject();
            for(auto c:writes_)if(!host.Mapped(c.address,c.bytes))Reject();
            for(auto c:controls_)if(!host.Mapped(c.address,c.bytes))Reject();
            if(indices_.bytes&&!host.Mapped(indices_.address,indices_.bytes))Reject();
        }
        RowsMapped(host);return reusable;
    }
public:
    template<class Context,class Host>NativeGatherReadPlan(const Context&ctx,const NativeGatherReadRegion&r,Host&host,
            std::span<const NativeBatchSpan>writes={},std::span<const NativeBatchSpan>controls={},const NativeGatherPathSelection*selection=nullptr):region_(&r),stack_(ctx.esp),writes_(writes),controls_(controls){
        if(r.end<=r.begin||r.end-r.begin>4096||!Saved(r.counter_register)||Reg(ctx,r.counter_register)||ctx.df||
           !r.frame_bytes||r.frame_bytes>65536||r.immutable_words.empty()||r.immutable_words.size()>kWords||
           r.paths.empty()||r.paths.size()>128||r.readonly.size()>16||writes.size()>4||controls.size()>4||!r.valid_code||!r.valid_code())Reject();
        frame_={Add(stack_,r.frame_begin,r.frame_bytes),r.frame_bytes};if(!host.Mapped(frame_.address,frame_.bytes))Reject();
        for(unsigned reg:{3u,5u,6u,7u})registers_[reg]=Reg(ctx,reg);
        for(size_t n=0;n<r.immutable_words.size();++n){const int32_t word=r.immutable_words[n];
            if((word&3)||(n&&word<=r.immutable_words[n-1]))Reject();const auto at=Add(stack_,word,4);if(!Covers(frame_,at,4))Reject();words_[n]=host.Read(at);
        }
        count_=Word(r.count_word);if(!count_||count_>UINT32_MAX/256u)Reject();
        if(r.entry_reload_register!=UINT32_MAX&&Reg(ctx,r.entry_reload_register)!=Word(r.entry_reload_word))Reject();
        if(selection&&selection->Matches(r)){
            immutable_offsets_=r.immutable_words.data();immutable_word_count_=uint8_t(r.immutable_words.size());
            const auto selected=selection->Choose(words_,registers_);if(selected>=r.paths.size())Reject();path_=&r.paths[selected];
        }else{
            unsigned matches=0;
            for(const auto&p:r.paths){if(p.conditions.size()>8||p.reads.empty()||p.reads.size()>64)Reject();bool match=true;
                for(auto c:p.conditions){const bool nonzero=ConditionValue(c)!=0;if(nonzero!=c.nonzero)match=false;}
                if(match){path_=&p;++matches;}
            }if(matches!=1)Reject();
        }
        for(auto c:path_->conditions){if(!c.binding.frame)Use(c.binding);}
        const auto&checkpoint=path_->checkpoint;
        if(checkpoint.pc<r.begin||checkpoint.pc>=r.end||!Saved(checkpoint.reg)||checkpoint.reg==r.counter_register||
           checkpoint.index.scale!=1||checkpoint.index.stride_word!=INT32_MIN)Reject();ValidateIndex(checkpoint.index,false);
        if(checkpoint.index.kind==NativeGatherIndexKind::Indirect16){
            Use(checkpoint.index.table);const uint64_t bytes=uint64_t(count_)*2;if(bytes>UINT32_MAX)Reject();
            const auto root=Binding(checkpoint.index.table);indices_={Add(root,0,uint32_t(bytes)),uint32_t(bytes)};
        }
        unsigned tables=0;
        for(auto read:path_->reads){Use(read.binding);ValidateIndex(read.index,true);
            if(!read.bytes||read.bytes>16||!read.alignment||read.alignment>16||(read.alignment&(read.alignment-1)))Reject();
            if(read.index_read){
                if(checkpoint.index.kind!=NativeGatherIndexKind::Indirect16||read.binding!=checkpoint.index.table||read.index.kind!=NativeGatherIndexKind::Iteration||read.index.scale!=2||
                   read.index.stride_word!=INT32_MIN||read.offset||read.bytes!=2)Reject();++tables;
            }else if(read.index.kind!=NativeGatherIndexKind::None&&!SameSelection(read.index,checkpoint.index))Reject();
        }
        if(tables!=(indices_.bytes?1u:0u))Reject();PrepareRows();Stable(ctx,host);Physical(host);
    }
private:
    template<const NativeGatherReadRegion*Fixed,class Context,class Host>void StartIterationImpl(const Context&ctx,uint32_t pc,Host&host){
        if(row_ready_||completed_>=count_||ctx.esp!=stack_||Reg(ctx,region_->counter_register)!=completed_||pc!=path_->checkpoint.pc)Reject();
        // The original MOVZX has already selected the index. The table span was
        // validated before that read, while backing ownership remained held.
        const bool physical_reusable=Stable(ctx,host);selected_=Reg(ctx,path_->checkpoint.reg);
        // Proven MOVZX provenance supplies the original CPU's loaded value.
        // A second memory read can see a later table value and reject a valid
        // original execution. Only enforce the certified unsigned width here.
        if(indices_.bytes?selected_>UINT16_MAX:selected_!=completed_)Reject();row_count_=0;
        if(recipe_rows_>kRows)Reject();row_count_=recipe_rows_;
        for(size_t n=0;n<row_count_;++n)rows_[n].span={};
        for(size_t i=0;i<recipe_count_;++i){const auto&recipe=recipes_[i];
            const int64_t at=recipe.base+int64_t(selected_)*recipe.scale;
            if(at<0||at>UINT32_MAX||!InlineSpan(uint32_t(at),recipe.bytes)||uint32_t(at)%recipe.alignment)Reject();
            auto&span=rows_[recipe.row].span;
            if(!span.bytes)span={uint32_t(at),recipe.bytes};
            else{const uint64_t low=std::min(span.address,uint32_t(at)),high=std::max(uint64_t(span.address)+span.bytes,uint64_t(at)+recipe.bytes);
                if(high-low>UINT32_MAX)Reject();span={uint32_t(low),uint32_t(high-low)};}
        }
        // The backing lease and logical input synchronization remain held.
        // Since Stable above, only local arithmetic over snapshots/immutable
        // descriptors ran: no guest writes, host calls or ownership release.
        // Reuse only that same-operation fixed-domain result. Every new row is
        // still mapped and normalized,and every physical alias checked afresh.
        if(!row_count_)Reject();RowsMapped(host);PhysicalImpl<Fixed>(host,physical_reusable);row_ready_=true;
    }
public:
    template<class Context,class Host>void StartIteration(const Context&ctx,uint32_t pc,Host&host){StartIterationImpl<nullptr>(ctx,pc,host);}
    template<const NativeGatherReadRegion&Fixed,class Context,class Host>void StartIterationStatic(const Context&ctx,uint32_t pc,Host&host){if(region_!=&Fixed)Reject();StartIterationImpl<&Fixed>(ctx,pc,host);}
    template<class Context,class Host>void Revalidate(const Context&ctx,Host&host)const{
        if(!row_ready_||Reg(ctx,region_->counter_register)!=completed_)Reject();physical_ready_=false;Stable(ctx,host);Physical(host);
        // Do not fetch the table again here. An older-work drain may change it,
        // while the CPU correctly retains its previously selected index.
    }
private:
    friend class NativeGatherPrimitiveTransaction;
    template<uint32_t Register,uint32_t Counter,uint32_t Scale,bool VerifyInputs,class Context,class Host>void CheckWriterStatic(const NativeGatherReadRegion&fixed,const Context&ctx,Host&host)const{
        static_assert(Saved(Register)&&Saved(Counter)&&Register!=Counter&&Scale>0&&Scale<=4096);
        if(region_!=&fixed||!row_ready_||uint64_t(selected_)*Scale>UINT32_MAX||Reg(ctx,Register)!=selected_*Scale||Reg(ctx,Counter)!=completed_)Reject();
        if constexpr(VerifyInputs)InputsStable(ctx,host);
    }
    template<bool VerifyInputs,class Context,class Host>void CheckWriterImpl(const Context&ctx,const NativeGatherWitness&w,Host&host)const{
        if(!row_ready_||!Saved(w.reg)||w.reg==region_->counter_register||!SameSelection(w.index,path_->checkpoint.index)||
           !w.index.scale||w.index.scale>4096||w.index.stride_word!=INT32_MIN||uint64_t(selected_)*w.index.scale>UINT32_MAX||
           Reg(ctx,w.reg)!=selected_*w.index.scale||Reg(ctx,region_->counter_register)!=completed_)Reject();
        // The mapping/backing lease remains held between checkpoints. A drain
        // must explicitly Revalidate after reacquisition, before further reads.
        // Repeating the physical-domain scan for each attribute adds no proof
        // while that same lease is held.
        if constexpr(VerifyInputs)InputsStable(ctx,host);
    }
public:
    template<class Context,class Host>void CheckWriter(const Context&ctx,const NativeGatherWitness&w,Host&host)const{CheckWriterImpl<true>(ctx,w,host);}
    void Advance(){if(!row_ready_||completed_>=count_)Reject();++completed_;row_ready_=false;row_count_=0;}
    template<class Context,class Host>void Complete(const Context&ctx,Host&host)const{
        if(row_ready_||completed_!=count_||ctx.esp!=stack_||Reg(ctx,region_->counter_register)!=count_)Reject();Stable(ctx,host);Physical(host);
    }
    uint32_t PlannedVertices()const{return count_;}
    uint32_t CompletedVertices()const{return completed_;}
    uint32_t SelectedIndex()const{if(!row_ready_)Reject();return selected_;}
    uint32_t SelectedPath()const{return uint32_t(path_-region_->paths.data());}
    bool MatchesCheckpoint(uint32_t pc)const{return pc==path_->checkpoint.pc;}
};
} // namespace temp_recomp
