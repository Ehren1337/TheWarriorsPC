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
// Carried forward from the project's bundled runtime/gpu/native_recording.h.
// Bounded recording of actual native calls; frontend addresses stay outside.
#pragma once
#include "native_render_record.h"
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
namespace temp_recomp {
struct RecordingTargetInfo {gpu::Surface surface;bool depth=false;uintptr_t generation=0;};
class NativeRecording {
public:
    using TargetLookup=std::function<RecordingTargetInfo(const gpu::Surface&,bool)>;
    using ImageLookup=std::function<std::optional<RecordingTargetInfo>(const gpu::ImageView&)>;
    struct TrackedTarget {gpu::Surface surface;bool depth;uintptr_t generation;RenderRecord::Target handle;};
    struct VertexConstantGroup {
        uint64_t key=0;size_t instructions=0,draws=0;
        gpu::VertexConstantReads reads;
        bool programmable=false,known=true;
    };
    uint64_t vertex_upload_bytes_=0,vertex_upload_aligned_bytes_=0,vertex_upload_calls_=0;
    void VertexUploaded(unsigned bytes,unsigned aligned){vertex_upload_bytes_+=bytes;vertex_upload_aligned_bytes_+=aligned;++vertex_upload_calls_;}
    uint64_t VertexUploadBytes()const{return vertex_upload_bytes_;}
    uint64_t VertexUploadAlignedBytes()const{return vertex_upload_aligned_bytes_;}
    uint64_t VertexUploadCalls()const{return vertex_upload_calls_;}
    static constexpr size_t MaxVertexConstantGroups=1024;
    const auto&VertexConstants()const noexcept{return vertex_constants_;}
    size_t VertexConstantGroupsOmittedDraws()const noexcept{return vertex_omitted_draws_;}
    size_t VertexConstantMetadataBytes()const noexcept{return vertex_constants_.capacity()*sizeof(VertexConstantGroup)+sizeof(pending_constants_);}
    template<class Stream>void WriteVertexConstantUsage(Stream&out,bool extension)const{
        uint64_t accounted=0,dense=0,prefix=0,relative=0,unknown=0,fixed_function=0;
        for(const auto&g:vertex_constants_){
            accounted+=g.draws;if(!g.programmable)fixed_function+=g.draws;
            if(!g.known)unknown+=g.draws;if(g.reads.relative)relative+=g.draws;
            const auto vectors=extension||!g.known?192u:g.reads.RequiredVectors();
            const auto high=extension||!g.known?192u:g.reads.PrefixVectors();
            auto aligned=[](unsigned n){return uint64_t(((n?n:1)*16+255)&~255u);};
            dense+=g.draws*aligned(vectors);prefix+=g.draws*aligned(high);
        }
        out<<"{\"schema\":1,\"scope\":\"Semantic native-program reads;conservative,no GPU compiler liveness. Layout estimates are not applied.\",\"applied\":false,\"shader_extension_active\":"<<(extension?"true":"false")
           <<",\"draws\":"<<draws_<<",\"accounted_draws\":"<<accounted<<",\"omitted_draws\":"<<vertex_omitted_draws_
           <<",\"counts_complete\":"<<(!failed_&&!vertex_omitted_draws_&&accounted==draws_?"true":"false")
           <<",\"full_upload_bytes\":"<<uint64_t(draws_)*3072<<",\"hypothetical_dense_aligned_bytes\":"<<dense
           <<",\"hypothetical_prefix_aligned_bytes\":"<<prefix<<",\"relative_draws\":"<<relative<<",\"unknown_draws\":"<<unknown
           <<",\"fixed_function_draws\":"<<fixed_function<<",\"metadata_bytes\":"<<VertexConstantMetadataBytes()<<",\"groups\":[";
        bool first=true;for(const auto&g:vertex_constants_){
            if(!first)out<<',';first=false;
            out<<"{\"program_key\":\""<<g.key<<"\",\"instructions\":"<<g.instructions<<",\"draws\":"<<g.draws
               <<",\"programmable\":"<<(g.programmable?"true":"false")<<",\"known\":"<<(g.known?"true":"false")
               <<",\"relative\":"<<(g.reads.relative?"true":"false")<<",\"required_vectors\":"<<(g.known?g.reads.RequiredVectors():192u)
               <<",\"prefix_vectors\":"<<(g.known?g.reads.PrefixVectors():192u)<<",\"fixed_registers\":[";
            bool first_register=true;for(unsigned n=0;n<192;++n)if(g.reads.Contains(n)){if(!first_register)out<<',';first_register=false;out<<n;}
            out<<"]}";
        }
        out<<"]}\n";
    }

private:
    gpu::Backend&backend_;TargetLookup target_lookup_;ImageLookup image_lookup_;size_t limit_;
    std::shared_ptr<RenderRecord>record_;
    std::vector<TrackedTarget>targets_;
    std::vector<std::shared_ptr<const ImageRecord>>images_;
    std::unordered_map<uint64_t,std::vector<size_t>>image_hashes_;
    std::optional<RenderRecord::PreparedDraw> pending_;
    std::string error_;
    bool failed_=false;
    unsigned internal_depth_=0;uint32_t active_visibility_=0,visibility_prefix_=0;uint64_t active_native_visibility_=0;
    struct CapturedQuery{uint32_t token;std::shared_ptr<gpu::VisibilityResultState>value;uint32_t prefix=0;};
    std::vector<CapturedQuery>queries_;
    size_t draws_=0,clears_=0,copies_=0,updates_=0;
    std::vector<VertexConstantGroup>vertex_constants_;
    std::optional<VertexConstantGroup>pending_constants_;
    size_t vertex_omitted_draws_=0;
    void PrepareVertexConstants(const gpu::State&s){
        VertexConstantGroup g;
        if(s.vs&&s.vs->native_program){const auto&p=*s.vs->native_program;g.programmable=true;g.key=p.Key();g.instructions=p.Size();g.known=gpu::VertexConstantUsage(p,g.reads);}
        pending_constants_=g;
    }
    void CommitVertexConstants(){
        if(!pending_constants_)throw std::logic_error("Missing native vertex-constant observation");
        const auto&current=*pending_constants_;
        for(auto&g:vertex_constants_)if(g.key==current.key&&g.instructions==current.instructions&&g.programmable==current.programmable&&g.known==current.known&&g.reads==current.reads){++g.draws;pending_constants_.reset();return;}
        if(vertex_constants_.size()<MaxVertexConstantGroups){auto g=current;g.draws=1;vertex_constants_.push_back(g);}else ++vertex_omitted_draws_;
        pending_constants_.reset();
    }

    RenderRecord::Target Target(const gpu::Surface&s,bool depth){
        if(!gpu::SurfaceBound(s))return 0;const auto info=target_lookup_(s,depth);
        for(const auto&t:targets_)if(t.surface.native.identity==info.surface.native.identity){
            if(t.depth!=depth||t.surface.native.width!=info.surface.native.width||t.surface.native.height!=info.surface.native.height||t.generation!=info.generation)throw std::runtime_error("Native recording target alias/generation changed");return t.handle;
        }
        InternalScope internal(this);auto snapshot=backend_.ExportTarget(info.surface,depth,limit_);auto handle=record_->AddSnapshotTarget(info.surface.native,std::move(snapshot));auto only=info.surface;
        const auto depth_format=only.storage.depth_format;only.storage={};only.storage.depth_format=depth_format;only.header=only.data=only.format=only.size=0;only.native.resource=0;targets_.push_back({only,depth,info.generation,handle});return handle;
    }
    std::shared_ptr<const ImageRecord> Image(const gpu::ImageView&view,const gpu::PaletteView&palette){
        if(images_.size()>=65536)throw std::length_error("Native recording image count limit");
        InternalScope internal(this);auto image=CaptureCpuImage(view,palette,0xd0000000u+uint32_t(images_.size()),1,limit_);const auto hash=image->View().reader->Signature(image->View()).value;
        auto&bucket=image_hashes_[hash];for(auto index:bucket){const auto&old=images_[index];if(old->View().description==image->View().description&&old->View().bytes.size()==image->View().bytes.size()&&std::equal(old->View().bytes.begin(),old->View().bytes.end(),image->View().bytes.begin()))return old;}
        bucket.push_back(images_.size());images_.push_back(image);return image;
    }
public:
    // Capture staging copies may flush,but are not original source checkpoints.
    class InternalScope {
        NativeRecording*owner_;
    public:explicit InternalScope(NativeRecording*owner):owner_(owner){if(owner_)++owner_->internal_depth_;}
        ~InternalScope(){if(owner_)--owner_->internal_depth_;}
        InternalScope(const InternalScope&)=delete;InternalScope&operator=(const InternalScope&)=delete;
    };
    bool InternalCapture()const noexcept{return internal_depth_!=0;}
    void VisibilityBegan(uint64_t native){Try([&]{if(active_visibility_||!native)throw std::logic_error("Native capture query was restarted without End or identity");active_visibility_=record_->BeginVisibility();active_native_visibility_=native;visibility_prefix_=0;});}
    void VisibilityContinued(uint64_t native,uint32_t prefix){Try([&]{if(active_visibility_||!native)throw std::logic_error("Invalid continued native query identity");active_visibility_=record_->BeginVisibility(true);active_native_visibility_=native;visibility_prefix_=prefix;});}
    bool VisibilityActive()const noexcept{return active_visibility_!=0;}
    void VisibilityBoundaryEnded(uint64_t native,uint32_t samples){Try([&]{
        if(!active_visibility_||native!=active_native_visibility_)throw std::logic_error("Native ending query boundary identity changed");
        const auto token=record_->EndVisibility(true);record_->DeferVisibility(token,uint32_t(samples-visibility_prefix_));active_visibility_=0;active_native_visibility_=0;visibility_prefix_=0;
    });}
    template<class Observe>void VisibilityEnded(gpu::VisibilityReport report,Observe&&observe){Try([&]{
        if(!active_visibility_||report.value!=active_native_visibility_)throw std::logic_error("Native capture query identity differs from its beginning");
        const auto token=record_->EndVisibility();auto value=std::make_shared<gpu::VisibilityResultState>();queries_.push_back({token,value,visibility_prefix_});
        observe(std::move(value));active_visibility_=0;active_native_visibility_=0;visibility_prefix_=0;
    });}
    void Flushed(){Try([&]{
        record_->Flush();for(const auto&query:queries_){auto value=query.value->Read();if(!value)throw std::runtime_error("Flushed captured visibility result unavailable");record_->ObserveVisibility(query.token,uint32_t(value->samples-query.prefix));}queries_.clear();
    });}
    NativeRecording(gpu::Backend&backend,TargetLookup targets,ImageLookup images,size_t limit=RenderRecord::DefaultLimit):backend_(backend),target_lookup_(std::move(targets)),image_lookup_(std::move(images)),limit_(limit),record_(std::make_shared<RenderRecord>(limit)){}
    template<class Fn>void Try(Fn&&fn)noexcept{if(failed_)return;try{fn();}catch(const std::exception&e){Fail(e.what());}catch(...){Fail("Unknown native recording failure");}}
    void Fail(const char*reason)noexcept{if(!failed_){failed_=true;try{error_=reason;}catch(...){}}pending_.reset();pending_constants_.reset();}
    void BeforeDraw(const gpu::State&source,const gpu::Assembled&geometry,uint32_t count){Try([&]{if(pending_)throw std::logic_error("Nested native draw capture");auto state=source;if(!state.pipeline.depth_enabled&&!state.pipeline.stencil_enabled)state.zs={};const auto rt=Target(state.rt,false),zs=Target(state.zs,true);DrawRecord::Images owners;RenderRecord::StageTargets sampled{};
        for(size_t i=0;i<4;++i)if(gpu::ImageBound(state.images[i])){if(auto target=image_lookup_(state.images[i]))sampled[i]=Target(target->surface,target->depth);else owners[i]=Image(state.images[i],state.palette_views[i]);}
        pending_.emplace(record_->Prepare(rt,zs,state,geometry,count,std::move(owners),sampled));PrepareVertexConstants(source);});}
    void AfterDraw(){Try([&]{if(!pending_)throw std::logic_error("Missing prepared native draw");record_->Commit(std::move(*pending_));CommitVertexConstants();pending_.reset();++draws_;});}
    void BeforeClear(const gpu::State&s,uint32_t flags){Try([&]{if(flags&gpu::kClearTarget)Target(s.rt,false);if(flags&(gpu::kClearZ|gpu::kClearStencil))Target(s.zs,true);});}
    void AfterClear(const gpu::State&s,uint32_t count,const uint8_t*rects,uint32_t flags,uint32_t colour,float z,uint32_t stencil){Try([&]{std::vector<gpu::CopyRect>owned(count);if(count){if(!rects)throw std::invalid_argument("Missing native clear rectangles");std::memcpy(owned.data(),rects,size_t(count)*sizeof(gpu::CopyRect));}record_->Clear(flags&gpu::kClearTarget?Target(s.rt,false):0,flags&(gpu::kClearZ|gpu::kClearStencil)?Target(s.zs,true):0,s.viewport,owned,flags,colour,z,stencil);++clears_;});}
    void BeforeCopy(const gpu::Surface&source,const gpu::Surface&destination){Try([&]{Target(source,false);Target(destination,false);});}
    void AfterCopy(const gpu::Surface&source,const gpu::Surface&destination,gpu::CopyRegions regions){Try([&]{record_->Copy(Target(source,false),Target(destination,false),regions);++copies_;});}
    void Uploaded(const gpu::Surface&surface,bool depth){Try([&]{InternalScope internal(this);const auto target=Target(surface,depth);auto snapshot=backend_.ExportTarget(surface,depth,limit_);record_->WriteSnapshot(target,std::move(snapshot));++updates_;});}
    void ObserveOutput(const gpu::Surface&s){Try([&]{Target(s,false);});}
    void Seal(){Try([&]{if(pending_)throw std::logic_error("Uncommitted native draw at frame boundary");if(active_visibility_)throw std::logic_error("Native capture query crosses its ending boundary");
        // No source wait is invented for asynchronous tail results. Replay
        // releases these after its operation timing boundary using real waits.
        for(const auto&query:queries_){auto value=query.value->Read();record_->DeferVisibility(query.token,value?std::optional<uint32_t>(uint32_t(value->samples-query.prefix)):std::nullopt);}queries_.clear();record_->Seal();});}
    bool Failed()const noexcept{return failed_;}const std::string&Error()const noexcept{return error_;}const std::vector<TrackedTarget>&Targets()const noexcept{return targets_;}
    const auto&Images()const noexcept{return images_;}const auto&Record()const noexcept{return record_;}
    size_t Draws()const noexcept{return draws_;}size_t Clears()const noexcept{return clears_;}size_t Copies()const noexcept{return copies_;}size_t Updates()const noexcept{return updates_;}
};
} // namespace temp_recomp
