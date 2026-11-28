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
// Carried forward from the project's bundled runtime/gpu/render_record.h.
// Bounded native target/clear/copy/draw history. No source command decoder.
#pragma once
#include "native_draw_record.h"
#include "target_snapshot.h"
#include <cmath>
#include <variant>
#include <optional>
#include <type_traits>
namespace temp_recomp {
class RenderRecord {
    friend class RenderArchive;
public:
    using Target=uint32_t; // One-based index,zero means unbound.
    using StageTargets=std::array<Target,4>;
    struct InitialClear {uint32_t colour=0;float depth=1;uint32_t stencil=0;};
private:
    struct TargetRecord {gpu::SurfaceDescription description;bool depth;InitialClear initial;std::shared_ptr<const TargetSnapshot>snapshot;};
    struct ClearRecord {Target rt,zs;gpu::Viewport viewport;std::vector<gpu::CopyRect>rects;uint32_t flags,colour,stencil;float z;};
    struct CopyRecord {Target source,destination;std::vector<gpu::CopyRect>rects;std::vector<gpu::CopyPoint>points;uint32_t behaviour;};
    struct Draw {Target rt,zs;StageTargets sampled;std::shared_ptr<const DrawRecord>record;};
    struct WriteRecord {Target target;std::shared_ptr<const TargetSnapshot>snapshot;};
    enum class VisibilityAction:uint8_t {Begin,End,Complete,Observe,Defer,BeginFragment,EndFragment};
    struct VisibilityRecord {VisibilityAction action;uint32_t token;std::optional<uint32_t>samples;};
    struct FlushRecord {};
    using Operation=std::variant<ClearRecord,CopyRecord,Draw,WriteRecord,VisibilityRecord,FlushRecord>;
public:
    class PreparedDraw {
        friend class RenderRecord;
        Draw draw_;std::vector<uint32_t>ids_;DrawRecord::Images images_;
        PreparedDraw(Draw draw,std::vector<uint32_t>ids,DrawRecord::Images images):draw_(std::move(draw)),ids_(std::move(ids)),images_(std::move(images)){}
    public:PreparedDraw(PreparedDraw&&)=default;PreparedDraw&operator=(PreparedDraw&&)=default;PreparedDraw(const PreparedDraw&)=delete;PreparedDraw&operator=(const PreparedDraw&)=delete;
    };
private:
    std::vector<TargetRecord> targets_;
    std::vector<Operation> operations_;
    std::vector<uint32_t> cpu_image_ids_;
    std::vector<std::shared_ptr<const ImageRecord>>held_images_;
    std::vector<std::shared_ptr<const gpu::VertexProgram>>held_vertex_programs_;
    size_t bytes_=0,target_bytes_=0,limit_;
    bool sealed_=false;
    std::vector<uint8_t>visibility_states_; // 1 active,2 ended,3 consumed/deferred,4 covered by Flush.
    uint32_t active_visibility_=0,visibility_pending_=0;
    size_t visibility_checkpoints_=0,visibility_observations_=0,visibility_deferred_=0,visibility_count_checks_=0,visibility_begin_fragments_=0,visibility_end_fragments_=0,flushes_=0;
    const TargetRecord& Required(Target t)const{
        if(!t||t>targets_.size())throw std::invalid_argument("Unknown recorded target");return targets_[t-1];
    }
    void Optional(Target t,bool depth)const{if(t&&Required(t).depth!=depth)throw std::invalid_argument("Recorded target kind differs");}
    void Space(size_t bytes)const{if(bytes>limit_||bytes_>limit_-bytes)throw std::length_error("Native render record byte limit");}
    static bool SameVertexProgram(const gpu::VertexProgram&a,const gpu::VertexProgram&b){
        if(a.Key()!=b.Key()||a.Size()!=b.Size())return false;
        for(size_t i=0;i<a.Size();++i)if(!(a.Read(i)==b.Read(i)))return false;
        return true;
    }
    static size_t VertexProgramCharge(const gpu::VertexProgram&p){
        if(p.Size()>SIZE_MAX/sizeof(gpu::VertexInstruction))throw std::length_error("Recorded vertex program overflow");
        const size_t code=p.Size()*sizeof(gpu::VertexInstruction);const auto*layout=p.ConstantLayout();const size_t metadata=layout?layout->MetadataBytes():0;
        if(metadata>SIZE_MAX-code)throw std::length_error("Recorded vertex metadata overflow");return code+metadata;
    }
    void Mutable()const{if(sealed_)throw std::logic_error("Native render record is sealed");if(operations_.size()>=32768)throw std::length_error("Native render record operation limit");}
    static gpu::SurfaceDepthFormat SnapshotDepthFormat(TargetDataFormat format) {
        if (format == TargetDataFormat::Depth32Float) return gpu::SurfaceDepthFormat::F16;
        if (format == TargetDataFormat::Depth32FloatStencil8) return gpu::SurfaceDepthFormat::F24Stencil8;
        return gpu::SurfaceDepthFormat::Fixed;
    }
    static gpu::Surface Surface(const TargetRecord&t,uint32_t identity){gpu::Surface s;s.native=t.description;s.native.identity=identity;s.native.resource=0;if(t.snapshot)s.storage.depth_format=SnapshotDepthFormat(t.snapshot->Description().format);return s;}
    void Source(Target t,const gpu::Surface&s,bool depth)const{
        Optional(t,depth);
        if(bool(t)!=gpu::SurfaceBound(s))throw std::invalid_argument("Recorded output target binding is unresolved");
        if(t){const auto&d=Required(t).description;if(s.native.identity!=d.identity||s.native.width!=d.width||s.native.height!=d.height)throw std::invalid_argument("Recorded source target description differs");}
    }
public:
    static constexpr size_t DefaultLimit=64u*1024*1024;
    explicit RenderRecord(size_t limit=DefaultLimit):limit_(limit){}
    RenderRecord(const RenderRecord&)=delete;RenderRecord&operator=(const RenderRecord&)=delete;
    // Initial state must be known,not inferred from a stale CPU mirror. These
    // explicit clears model new/fully cleared native targets. Importing arbitrary
    // preexisting GPU colour/depth contents needs a separate exact snapshot API.
    Target AddTarget(gpu::SurfaceDescription description,bool depth,InitialClear initial,std::shared_ptr<const TargetSnapshot>snapshot={}){
        Mutable();if(!description.identity||!gpu::ValidSurfaceDescription(description)||!std::isfinite(initial.depth)||targets_.size()>=128)throw std::invalid_argument("Invalid recorded target initialization");
        for(const auto&t:targets_)if(t.description.identity==description.identity)throw std::invalid_argument("Recorded target identity/generation or storage alias already exists");
        size_t target_bytes=size_t(description.width)*description.height*4;
        if (snapshot) {
            const auto& d = snapshot->Description();
            if (d.logical_width != description.width || d.logical_height != description.height ||
                depth != IsDepthSnapshot(d.format))
                throw std::invalid_argument("Recorded target snapshot description differs");
            target_bytes = snapshot->Bytes();

        }
        if(target_bytes>limit_||target_bytes_>limit_-target_bytes)throw std::length_error("Native render record logical target byte limit");
        const size_t bytes=sizeof(TargetRecord)+(snapshot?snapshot->Bytes():0);Space(bytes);description.resource=0;targets_.push_back({description,depth,initial,std::move(snapshot)});bytes_+=bytes;target_bytes_+=target_bytes;return uint32_t(targets_.size());
    }
    Target AddSnapshotTarget(gpu::SurfaceDescription description,std::shared_ptr<const TargetSnapshot>snapshot){if(!snapshot)throw std::invalid_argument("Missing recorded target snapshot");const bool depth=IsDepthSnapshot(snapshot->Description().format);return AddTarget(description,depth,{},std::move(snapshot));}
    void Clear(Target rt,Target zs,gpu::Viewport viewport,std::span<const gpu::CopyRect>rects,uint32_t flags,uint32_t colour,float z,uint32_t stencil){
        Mutable();Optional(rt,false);Optional(zs,true);
        if(!flags||(flags&~uint32_t(gpu::kClearTarget|gpu::kClearZ|gpu::kClearStencil))||((flags&gpu::kClearTarget)&&!rt)||((flags&(gpu::kClearZ|gpu::kClearStencil))&&!zs)||!std::isfinite(z)||rects.size()>UINT32_MAX/sizeof(gpu::CopyRect)||(!rects.empty()&&!rects.data()))throw std::invalid_argument("Invalid recorded native clear");
        const size_t bytes=sizeof(Operation)+rects.size()*sizeof(gpu::CopyRect);Space(bytes);ClearRecord clear{rt,zs,viewport,{rects.begin(),rects.end()},flags,colour,stencil,z};operations_.emplace_back(std::move(clear));bytes_+=bytes;
    }
    void Copy(Target source,Target destination,gpu::CopyRegions regions){
        Mutable();if(Required(source).depth||Required(destination).depth||!gpu::ValidHostCopyRegions(regions))throw std::invalid_argument("Unsupported recorded native copy");
        const size_t bytes=sizeof(Operation)+regions.rects.size_bytes()+regions.points.size_bytes();Space(bytes);
        CopyRecord copy{source,destination,{regions.rects.begin(),regions.rects.end()},{regions.points.begin(),regions.points.end()},regions.behavior};operations_.emplace_back(std::move(copy));bytes_+=bytes;
    }
    PreparedDraw Prepare(Target rt,Target zs,const gpu::State&state,const gpu::Assembled&geometry,uint32_t count,DrawRecord::Images images={},StageTargets sampled={}){
        Mutable();Source(rt,state.rt,false);Source(zs,state.zs,true);DrawRecord::TargetStages target_stages{};std::vector<uint32_t>ids;
        for(size_t i=0;i<4;++i){
            if(sampled[i]){const auto&t=Required(sampled[i]);const auto&v=state.images[i];
                if(v.identity!=t.description.identity||v.description.width!=t.description.width||v.description.height!=t.description.height||bool(v.description.shadow)!=t.depth)
                    throw std::invalid_argument("Recorded GPU stage does not match its target");target_stages[i]=true;
            }else if(images[i]){for(const auto&t:targets_)if(state.images[i].identity==t.description.identity&&state.images[i].description.width==t.description.width&&state.images[i].description.height==t.description.height)
                    throw std::invalid_argument("Registered target input needs recorded GPU history,not CPU image bytes");ids.push_back(images[i]->View().identity);}
        }
        Space(sizeof(Operation)+ids.size()*sizeof(uint32_t));
        auto draw=CaptureDraw(state,geometry,count,images,limit_,target_stages);
        return PreparedDraw{Draw{rt,zs,sampled,std::move(draw)},std::move(ids),std::move(images)};
    }
    void Commit(PreparedDraw prepared){
        Mutable();size_t shared=0;std::vector<std::shared_ptr<const ImageRecord>>fresh;
        for(size_t i=0;i<4;++i)if(const auto&image=prepared.images_[i]){
            bool duplicate=false;for(size_t j=0;j<i;++j)duplicate|=prepared.images_[j]==image;if(duplicate)continue;
            if(std::find(held_images_.begin(),held_images_.end(),image)!=held_images_.end())shared+=image->Bytes()+sizeof(ImageRecord);else fresh.push_back(image);
        }
        // CaptureDraw already copied the source reader into an owned native
        // program. Share only those immutable copies,after complete IR equality.
        // Constants/layouts stay per draw;no source handle or decoder is retained.
        auto program=prepared.draw_.record->payload_->state.vs->native_program;
        std::shared_ptr<const gpu::VertexProgram>canonical;
        if(program)for(const auto&old:held_vertex_programs_)if(SameVertexProgram(*program,*old)){canonical=old;break;}
        if(canonical)shared+=VertexProgramCharge(*program);
        const bool fresh_program=program&&!canonical;
        if(shared>prepared.draw_.record->Bytes())throw std::logic_error("Invalid shared draw payload accounting");
        const size_t bytes=sizeof(Operation)+prepared.ids_.size()*sizeof(uint32_t)+prepared.draw_.record->Bytes()-shared+fresh.size()*sizeof(std::shared_ptr<const ImageRecord>)+(fresh_program?sizeof(program):0);Space(bytes);
        cpu_image_ids_.reserve(cpu_image_ids_.size()+prepared.ids_.size());operations_.reserve(operations_.size()+1);held_images_.reserve(held_images_.size()+fresh.size());held_vertex_programs_.reserve(held_vertex_programs_.size()+fresh_program);
        if(canonical)prepared.draw_.record->payload_->state.vs->native_program=std::move(canonical);
        else if(fresh_program)held_vertex_programs_.push_back(std::move(program));
        cpu_image_ids_.insert(cpu_image_ids_.end(),prepared.ids_.begin(),prepared.ids_.end());held_images_.insert(held_images_.end(),fresh.begin(),fresh.end());operations_.emplace_back(std::move(prepared.draw_));bytes_+=bytes;
    }
    void Capture(Target rt,Target zs,const gpu::State&state,const gpu::Assembled&geometry,uint32_t count,DrawRecord::Images images={},StageTargets sampled={}){Commit(Prepare(rt,zs,state,geometry,count,std::move(images),sampled));}
    void WriteSnapshot(Target target,std::shared_ptr<const TargetSnapshot>snapshot){
        Mutable();const auto&t=Required(target);if(!snapshot)throw std::invalid_argument("Missing recorded target update");const auto&d=snapshot->Description();
        const auto format=t.snapshot?t.snapshot->Description().format:(t.depth?TargetDataFormat::Depth24Stencil8:TargetDataFormat::Bgra8);
        if(d.logical_width!=t.description.width||d.logical_height!=t.description.height||d.format!=format||(t.snapshot&&d!=t.snapshot->Description()))throw std::invalid_argument("Recorded target update storage differs");
        const size_t bytes=sizeof(Operation)+snapshot->Bytes();Space(bytes);operations_.emplace_back(WriteRecord{target,std::move(snapshot)});bytes_+=bytes;
    }
    // Tokens are recording-local ordinals,never backend handles or guest addresses.
    uint32_t BeginVisibility(bool fragment=false){
        Mutable();if(active_visibility_||visibility_pending_>=128)throw std::invalid_argument("Recorded visibility nesting/capacity invalid");
        Space(sizeof(Operation)+1);visibility_states_.reserve(visibility_states_.size()+1);operations_.reserve(operations_.size()+1);
        const auto token=uint32_t(visibility_states_.size()+1);operations_.emplace_back(VisibilityRecord{fragment?VisibilityAction::BeginFragment:VisibilityAction::Begin,token,{}});
        visibility_states_.push_back(1);visibility_begin_fragments_+=fragment;active_visibility_=token;++visibility_pending_;bytes_+=sizeof(Operation)+1;return token;
    }
    uint32_t EndVisibility(bool fragment=false){
        Mutable();if(!active_visibility_)throw std::invalid_argument("Recorded visibility End without Begin");
        Space(sizeof(Operation));const auto token=active_visibility_;operations_.emplace_back(VisibilityRecord{fragment?VisibilityAction::EndFragment:VisibilityAction::End,token,{}});
        visibility_states_[token-1]=2;visibility_end_fragments_+=fragment;active_visibility_=0;bytes_+=sizeof(Operation);return token;
    }
    void CompleteVisibility(uint32_t token,std::optional<uint32_t>samples={}){
        Mutable();if(!token||token>visibility_states_.size()||(visibility_states_[token-1]!=2&&visibility_states_[token-1]!=4))throw std::invalid_argument("Recorded visibility completion identity/scope invalid");
        Space(sizeof(Operation));operations_.emplace_back(VisibilityRecord{VisibilityAction::Complete,token,samples});
        visibility_states_[token-1]=3;--visibility_pending_;++visibility_checkpoints_;visibility_count_checks_+=bool(samples);bytes_+=sizeof(Operation);
    }
    // A real earlier full Flush already covers this report. Preserve it in
    // the stream;observation must not add another flush/reclamation checkpoint.
    void ObserveVisibility(uint32_t token,std::optional<uint32_t>samples={}){
        Mutable();if(!token||token>visibility_states_.size()||visibility_states_[token-1]!=4)throw std::invalid_argument("Recorded visibility observation lacks a preceding Flush");
        Space(sizeof(Operation));operations_.emplace_back(VisibilityRecord{VisibilityAction::Observe,token,samples});visibility_states_[token-1]=3;
        --visibility_pending_;++visibility_observations_;visibility_count_checks_+=bool(samples);bytes_+=sizeof(Operation);
    }
    // Asynchronous results are released AFTER the operation timing boundary.
    // This is replay cleanup,never a claimed source-side completion checkpoint.
    void DeferVisibility(uint32_t token,std::optional<uint32_t>samples={}){
        Mutable();if(!token||token>visibility_states_.size()||(visibility_states_[token-1]!=2&&visibility_states_[token-1]!=4))throw std::invalid_argument("Recorded visibility deferred identity/scope invalid");
        Space(sizeof(Operation));operations_.emplace_back(VisibilityRecord{VisibilityAction::Defer,token,samples});visibility_states_[token-1]=3;
        --visibility_pending_;++visibility_deferred_;visibility_count_checks_+=bool(samples);bytes_+=sizeof(Operation);
    }
    void Flush(){Mutable();Space(sizeof(Operation));operations_.emplace_back(FlushRecord{});for(auto&state:visibility_states_)if(state==2)state=4;++flushes_;bytes_+=sizeof(Operation);}
    size_t VisibilityQueries()const noexcept{return visibility_states_.size();}
    size_t VisibilityCheckpoints()const noexcept{return visibility_checkpoints_;}
    size_t Flushes()const noexcept{return flushes_;}
    size_t VisibilityObservations()const noexcept{return visibility_observations_;}
    size_t DeferredVisibility()const noexcept{return visibility_deferred_;}
    size_t VisibilityCountChecks()const noexcept{return visibility_count_checks_;}
    size_t VisibilityBeginFragments()const noexcept{return visibility_begin_fragments_;}
    size_t VisibilityEndFragments()const noexcept{return visibility_end_fragments_;}
    void Seal(){if(sealed_)return;if(targets_.empty())throw std::invalid_argument("Empty native render history");if(visibility_pending_)throw std::invalid_argument("Unconsumed recorded visibility report");sealed_=true;}
    size_t Bytes()const noexcept{return bytes_;}size_t TargetBytes()const noexcept{return target_bytes_;}size_t Operations()const noexcept{return operations_.size();}size_t Targets()const noexcept{return targets_.size();}
    // Use a GPU-only native consumer and a fresh caller-reserved identity range.
    // Returned descriptors contain no CPU backing,borrowed decoder or pointers.
    std::vector<gpu::Surface> Replay(gpu::Backend&backend,uint32_t first_identity)const{
        return Replay(backend,first_identity,[]{},[]{});
    }
    // Instrument only recorded operations after validated target initialization.
    // Ordinary callers instantiate empty boundaries; no per-draw callback.
    template<class Begin,class End>
    std::vector<gpu::Surface> Replay(gpu::Backend&backend,uint32_t first_identity,Begin&&begin,End&&end)const{
        if(!sealed_||!first_identity||targets_.size()>uint64_t(UINT32_MAX)-first_identity+1)throw std::invalid_argument("Unsealed history or invalid replay identity range");
        if(backend.UsesSourceStateTables()||!backend.SupportsRecordedGeometry()||!backend.SupportsHostSurfaceTargets())throw std::logic_error("Backend lacks native history replay");
        for(const auto&t:targets_)if(t.snapshot&&!backend.SupportsTargetSnapshots())throw std::logic_error("Backend lacks exact target import");
        for(const auto&op:operations_)if(std::holds_alternative<WriteRecord>(op)&&!backend.SupportsTargetSnapshots())throw std::logic_error("Backend lacks exact target updates");
        bool copies=false;for(const auto&op:operations_)copies|=std::holds_alternative<CopyRecord>(op);if(copies&&!backend.SupportsHostCopies())throw std::logic_error("Backend lacks native history copies");
        if(!visibility_states_.empty()&&!backend.SupportsVisibilityReports())throw std::logic_error("Backend lacks recorded visibility queries");
        std::vector<gpu::VisibilityReport>visibility(visibility_states_.size());
        struct DeferredQuery{uint32_t token;std::optional<uint32_t>samples;};std::vector<DeferredQuery>deferred;deferred.reserve(visibility_deferred_);
        auto observe=[&](gpu::VisibilityReport&report,std::optional<uint32_t>samples,bool full){
            if(full)backend.CompleteVisibilityReport(report);else backend.WaitVisibilityReport(report);
            const auto result=backend.ReadVisibilityReport(report);if(!result)throw std::runtime_error("Completed recorded visibility result unavailable");
            if(samples&&result->samples!=*samples)throw std::runtime_error("Recorded visibility sample count differs");report={};
        };
        for(auto id:cpu_image_ids_)if(id>=first_identity&&uint64_t(id)-first_identity<targets_.size())throw std::invalid_argument("Replay target range aliases recorded CPU images");
        std::vector<gpu::Surface>bindings;bindings.reserve(targets_.size()+1);bindings.push_back({});
        for(size_t i=0;i<targets_.size();++i)bindings.push_back(Surface(targets_[i],first_identity+uint32_t(i)));
        for(size_t i=0;i<targets_.size();++i){const auto&t=targets_[i];if(t.snapshot){backend.ImportTarget(bindings[i+1],t.snapshot,limit_);continue;}gpu::State s;s.viewport={0,0,t.description.width,t.description.height,0,1};(t.depth?s.zs:s.rt)=bindings[i+1];backend.Clear(s,0,nullptr,t.depth?gpu::kClearZ|gpu::kClearStencil:gpu::kClearTarget,t.initial.colour,t.initial.depth,t.initial.stencil);}
        begin();
        for(const auto&op:operations_)std::visit([&](const auto&record){using T=std::decay_t<decltype(record)>;
            if constexpr(std::is_same_v<T,ClearRecord>){gpu::State s;s.rt=bindings[record.rt];s.zs=bindings[record.zs];s.viewport=record.viewport;backend.Clear(s,uint32_t(record.rects.size()),reinterpret_cast<const uint8_t*>(record.rects.data()),record.flags,record.colour,record.z,record.stencil);}
            else if constexpr(std::is_same_v<T,CopyRecord>)backend.CopyHost(bindings[record.source],bindings[record.destination],{record.rects,record.points,record.behaviour});
            else if constexpr(std::is_same_v<T,WriteRecord>)backend.ImportTarget(bindings[record.target],record.snapshot,limit_);
            else if constexpr(std::is_same_v<T,FlushRecord>)backend.Flush();
            else if constexpr(std::is_same_v<T,VisibilityRecord>){
                auto&report=visibility[record.token-1];
                if(record.action==VisibilityAction::Begin||record.action==VisibilityAction::BeginFragment)backend.BeginVisibilityReport();
                else if(record.action==VisibilityAction::End||record.action==VisibilityAction::EndFragment){report=backend.EndVisibilityReport();if(!report.value)throw std::runtime_error("Recorded visibility End returned no native identity");}
                else if(record.action==VisibilityAction::Defer)deferred.push_back({record.token,record.samples});
                else observe(report,record.samples,record.action==VisibilityAction::Complete);
            }
            else{DrawRecord::TargetBindings stages{};for(size_t i=0;i<4;++i)stages[i]=bindings[record.sampled[i]];record.record->Replay(backend,bindings[record.rt],bindings[record.zs],stages);}
        },op);
        end();for(const auto&query:deferred)observe(visibility[query.token-1],query.samples,false);return bindings;
    }
};
} // namespace temp_recomp
