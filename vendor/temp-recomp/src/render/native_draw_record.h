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
// Carried forward from the project's bundled runtime/gpu/draw_record.h.
// Owned native draw inputs. Target initialization/history belong to the session.
#pragma once
#include "native_graphics_backend.h"
#include "xbox_vertex_constants.h"
#include "native_geometry/record.h"
#include "native_image_record.h"
#include "native_target_image.h"

namespace temp_recomp {
class DrawRecord {
    friend class RenderArchive;
    friend class RenderRecord;
public:
    using Images=std::array<std::shared_ptr<const ImageRecord>,4>;
    using TargetStages=std::array<bool,4>;
    using TargetBindings=std::array<gpu::Surface,4>;
private:
    struct Payload {gpu::State state;Images images;TargetStages target_stages{};};
    std::shared_ptr<const Payload> payload_;
    std::shared_ptr<const GeometryRecord> geometry_;
    uint32_t shader_count_=0;
    static void Target(const gpu::Surface& source,const gpu::Surface& bound,bool depth){
        gpu::ValidateNativeSurface(bound,true,depth);
        if(gpu::SurfaceBound(source)!=gpu::SurfaceBound(bound)||
           (gpu::SurfaceBound(source)&&(source.native.width!=bound.native.width||source.native.height!=bound.native.height)))
            throw std::invalid_argument("Recorded draw target binding has different logical dimensions");
    }
public:
    static constexpr size_t DefaultLimit=GeometryRecord::DefaultLimit;
    // Source state/program readers must remain stable during synchronous capture.
    // Image owners must be CPU-authoritative snapshots with session identities,
    // not copied mirrors of GPU-authored targets/feedback. Missing bindings reject.
    DrawRecord(const gpu::State&source,const gpu::Assembled&geometry,uint32_t shader_count,
               Images images={},size_t limit=DefaultLimit,TargetStages target_stages={}):shader_count_(shader_count){
        gpu::ValidateNativeVertexBinding(source);
        if(!source.ps&&!source.fixed_pixel)throw std::invalid_argument("Recorded draw needs a native pixel program");
        if(!shader_count||source.scissor_count>8)throw std::invalid_argument("Invalid recorded draw count/scissors");
        for(const auto*target:{&source.rt,&source.zs})
            if(gpu::SurfaceBound(*target)&&(!gpu::SurfaceDescribed(target->native)||!gpu::ValidSurfaceDescription(target->native)))
                throw std::invalid_argument("Recorded draw needs native target descriptions");
        size_t bytes=0;auto reserve=[&](size_t n){if(n>limit||bytes>limit-n)throw std::length_error("Recorded draw byte limit");bytes+=n;};
        reserve(sizeof(Payload));auto payload=std::make_shared<Payload>();payload->state=source;payload->images=std::move(images);payload->target_stages=target_stages;auto&s=payload->state;
        // Geometry owns assembled vertex/index inputs. Source headers, windows
        // and state tables are not inputs to recorded native replay.
        s.streams={};s.index_buffer=s.index_data=s.base_vertex=s.vs_handle=0;s.rs={};s.tss={};s.textures={};s.palettes={};s.palette_views={};
        s.rt={};s.rt.native=source.rt.native;s.rt.native.resource=0;s.zs={};s.zs.native=source.zs.native;s.zs.native.resource=0;
        auto vs=std::make_shared<gpu::VertexShader>();reserve(sizeof(gpu::VertexShader)+sizeof(gpu::VertexLayout));
        vs->native_layout=gpu::CreateVertexLayout(source.vs->native_layout->Description());
        if(source.vs->native_program){
            const size_t count=source.vs->native_program->Size();
            if(count>SIZE_MAX/sizeof(gpu::VertexInstruction))throw std::length_error("Recorded vertex program overflow");
            reserve(count*sizeof(gpu::VertexInstruction));std::vector<gpu::VertexInstruction>program;program.reserve(count);
            for(size_t i=0;i<count;++i)program.push_back(source.vs->native_program->Read(i));
            vs->native_program=gpu::CreateNativeVertexProgram(std::move(program));
            if(const auto*layout=vs->native_program->ConstantLayout())reserve(layout->MetadataBytes());
        }
        s.vs=std::move(vs);
        if(source.ps){reserve(sizeof(gpu::PixelShader)+sizeof(gpu::PixelCombinerProgram));auto ps=std::make_shared<gpu::PixelShader>();ps->native_combiner=gpu::CreateNativePixelCombiner(source.ps->native_combiner->Description());s.ps=std::move(ps);}
        if(source.fixed_pixel){reserve(sizeof(gpu::FixedPixelProgram));s.fixed_pixel=gpu::CreateFixedPixelProgram(source.fixed_pixel->Description());}
        std::array<GeometryRecord::SharedPayload, 4> shared_images;
        size_t shared_count = 0;
        for(size_t i=0;i<4;++i){
            const bool bound=gpu::ImageBound(source.images[i]);const auto&owner=payload->images[i];
            if(target_stages[i]){
                if(!bound||owner||!ValidTargetImageDescription(source.images[i].description))throw std::invalid_argument("Invalid recorded GPU image binding");
                s.images[i]=source.images[i];s.images[i].resource=0;s.images[i].bytes={};s.images[i].layout_token=s.images[i].revision=0;s.images[i].reader=TargetImageSource();continue;
            }
            if((source.textures[i]&&!bound)||bound!=bool(owner))throw std::invalid_argument("Unresolved recorded native image binding");
            if(owner){auto description=source.images[i].description;description.flags&=~gpu::ImagePalette;
                if(!gpu::ValidImage(source.images[i])||description!=owner->View().description)
                    throw std::invalid_argument("Recorded image description differs from the draw");
                for(const auto*target:{&source.rt,&source.zs})
                    if(gpu::SurfaceDescribed(target->native)&&(source.images[i].identity==target->native.identity||owner->View().identity==target->native.identity))
                        throw std::invalid_argument("CPU image snapshot identity aliases a recorded target");
                bool counted=false;for(size_t j=0;j<i;++j)counted|=payload->images[j]==owner;
                if (!counted) {
                    const size_t footprint = owner->Bytes() + sizeof(ImageRecord);
                    reserve(footprint);
                    if (owner->HasOwnAllocation(owner)) shared_images[shared_count++] = {owner, footprint};
                }
                s.images[i] = owner->View();
            }else s.images[i]={};
        }
        // Keep every borrowed shader/image input alive through queued CPU upload.
        // Only independently owned images share a charge across distinct draws.
        const auto shared = std::span(shared_images).first(shared_count);
        if (shared.size_bytes() > limit - bytes) throw std::length_error("Recorded draw byte limit");
        geometry_ = GeometryRecord::CaptureCpu(geometry, limit - shared.size_bytes(), payload, bytes, shared);
        payload_ = std::move(payload);
    }
    DrawRecord(const DrawRecord&)=delete;
    DrawRecord&operator=(const DrawRecord&)=delete;
    void Replay(gpu::Backend&backend,const gpu::Surface&rt,const gpu::Surface&zs={},const TargetBindings&sampled={})const{
        if(backend.UsesSourceStateTables()||!backend.SupportsRecordedGeometry())throw std::logic_error("Backend lacks native recorded draw support");
        Target(payload_->state.rt,rt,false);Target(payload_->state.zs,zs,true);
        gpu::State state=payload_->state;state.rt=rt;state.zs=zs;
        for(size_t i=0;i<4;++i){auto&image=state.images[i];
            if(payload_->target_stages[i]){
                const auto&target=sampled[i];gpu::ValidateNativeSurface(target,true,image.description.shadow!=0);
                if(!gpu::SurfaceDescribed(target.native)||target.native.width!=image.description.width||target.native.height!=image.description.height)throw std::invalid_argument("Unresolved recorded GPU target input");
                image.identity=target.native.identity;image.resource=gpu::SurfaceResource(target);
            }else{
                if(gpu::SurfaceBound(sampled[i]))throw std::invalid_argument("Unexpected recorded GPU target input");
                if(gpu::ImageBound(image)){for(const auto*target:{&rt,&zs})if(gpu::SurfaceDescribed(target->native)&&image.identity==target->native.identity)throw std::invalid_argument("CPU recorded image aliases replay target");
                    for(const auto&target:sampled)if(gpu::SurfaceDescribed(target.native)&&image.identity==target.native.identity)throw std::invalid_argument("CPU recorded image aliases sampled GPU target");}
            }
        }
        backend.DrawRecordedGeometry(state,shader_count_,geometry_);
    }
    size_t Bytes()const noexcept{return geometry_->Bytes() + geometry_->SharedPayloads().size_bytes();}
};
inline std::shared_ptr<const DrawRecord> CaptureDraw(const gpu::State&s,const gpu::Assembled&geometry,uint32_t shader_count,
    DrawRecord::Images images={},size_t limit=DrawRecord::DefaultLimit,DrawRecord::TargetStages targets={}){return std::make_shared<const DrawRecord>(s,geometry,shader_count,std::move(images),limit,targets);}
} // namespace temp_recomp
