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
// Carried forward from the project's bundled runtime/gpu/render_archive.h.
// Versioned, bounded native renderer recording. Never writes host pointers or C++ padding.
// Local diagnostic assets only. Does not capture guest CPU execution or presentation.
#pragma once
#include "native_render_record.h"
#include <bit>
#include <filesystem>
#include <fstream>
#include <limits>
#include <unordered_map>
#include <memory>
namespace temp_recomp {
namespace archive_detail {
template<class A>void Fields(A&a,gpu::Viewport&v){a(v.x,v.y,v.w,v.h,v.min_z,v.max_z);}
template<class A>void Fields(A&a,gpu::SurfaceDescription&v){a(v.identity,v.width,v.height);}
template<class A>void Fields(A&a,TargetSnapshotDescription&v){a(v.logical_width,v.logical_height,v.width,v.height,v.offset_x,v.format);}
template<class A>void Fields(A&a,gpu::ImageDescription&v){
    a(v.width,v.height,v.depth,v.levels,v.format,v.flags,v.shadow,v.signed_channels);
    if (v.shadow == gpu::kF24ShadowDepth && a.version < 8)
        throw std::invalid_argument("F24 comparison image requires frame archive v8");
}
template<class A>void Fields(A&a,gpu::VertexAttribute&v){a(v.stream,v.offset,v.type);}
template<class A>void Fields(A&a,gpu::VertexLayoutDescription&v){a(v.inputs,v.stream_stride,v.pretransformed);}
template<class A>void Fields(A&a,gpu::VertexOperand&v){a(v.kind,v.index,v.lanes,v.negate,v.relative);}
template<class A>void Fields(A&a,gpu::VertexWrite&v){a(v.temporary,v.mask);}
template<class A>void Fields(A&a,gpu::VertexInstruction&v){a(v.vector,v.scalar,v.a,v.b,v.c,v.vector_write,v.scalar_write,v.output,v.output_mask,v.output_scalar,v.end);}
template<class A>void Fields(A&a,gpu::VertexElement&v){a(v.format,v.buffer,v.offset);}
template<class A>void Fields(A&a,gpu::CopyRect&v){a(v.left,v.top,v.right,v.bottom);}
template<class A>void Fields(A&a,gpu::CopyPoint&v){a(v.x,v.y);}
template<class A>void Fields(A&a,gpu::PixelTextureModes&v){a(v.operations);}
template<class A>void Fields(A&a,gpu::DrawControls::CombinerColors&v){a(v.c0,v.c1,v.final0,v.final1);}
template<class A>void Fields(A&a,gpu::DrawControls&v){a(v.alpha_test_enable,v.blend_enable,v.alpha_function,v.alpha_reference,v.blend_source,v.blend_destination,v.blend_color,v.blend_operation,v.depth_function,v.color_write_mask,v.depth_write,v.stencil_write_mask,v.stencil_function,v.stencil_reference,v.stencil_read_mask,v.stencil_depth_fail,v.stencil_pass,v.shade_mode,v.solid_offset_enable,v.slope_scale,v.depth_offset,v.combiner);}
template<class A>void Fields(A&a,gpu::PipelineState&v){a(v.blend_enabled,v.source_color,v.source_alpha,v.dest_color,v.dest_alpha,v.blend_operation,v.color_write_mask,v.depth_enabled,v.depth_write,v.depth_compare,v.stencil_enabled,v.stencil_compare,v.stencil_read_mask,v.stencil_write_mask,v.stencil_fail,v.stencil_depth_fail,v.stencil_pass,v.cull,v.fill,v.depth_bias_enabled,v.depth_bias,v.slope_bias,v.depth_range);}
template<class A>void Fields(A&a,gpu::PipelineDynamicState&v){a(v.blend_constant,v.blend_unorm8,v.blend_encoding,v.stencil_reference);}
template<class A>void Fields(A&a,gpu::SamplerState&v){a(v.address_u,v.address_v,v.address_w,v.flags,v.max_anisotropy,v.mip_bias,v.min_lod,v.max_lod,v.border,v.comparison);}
template<class A>void Fields(A&a,gpu::PixelConstantBindings&v){a(v.c0,v.c1,v.final0,v.final1);}
template<class A>void Fields(A&a,gpu::PixelTextureRoute&v){a(v.mapping,v.input_stage,v.clip);}
template<class A>void Fields(A&a,gpu::PixelTextureRouting&v){a(v.stages);}
template<class A>void Fields(A&a,gpu::CombinerInput&v){a(v.reg,v.mapping,v.alpha);}
template<class A>void Fields(A&a,gpu::CombinerLane&v){a(v.inputs,v.ab,v.cd,v.sum,v.mapping,v.dot_ab,v.dot_cd,v.mux,v.ab_blue_alpha,v.cd_blue_alpha);}
template<class A>void Fields(A&a,gpu::CombinerStage&v){a(v.rgb,v.alpha);}
template<class A>void Fields(A&a,gpu::CombinerFinal&v){a(v.inputs,v.enabled,v.clamp_sum,v.invert_specular,v.invert_temporary);}
template<class A>void Fields(A&a,gpu::PixelCombinerDescription&v){a(v.stages,v.final,v.textures,v.constants,v.stage_count,v.unique_constant0,v.unique_constant1,v.mux_high_bit);if(a.version>=7)a(v.adjust_texture_modes);else if(!v.adjust_texture_modes)throw std::invalid_argument("Explicit pixel modes require frame archive v7");}
template<class A>void Fields(A&a,gpu::FixedPixelArgument&v){a(v.source,v.alpha,v.invert);}
template<class A>void Fields(A&a,gpu::FixedPixelLane&v){a(v.operation,v.inputs);}
template<class A>void Fields(A&a,gpu::FixedPixelStage&v){a(v.color,v.alpha,v.output,v.projected,v.alpha_kill);}
template<class A>void Fields(A&a,gpu::FixedPixelDescription&v){a(v.stages,v.vertex_projects);}
template<class A>void Fields(A&a,gpu::FragmentState::Fog&v){a(v.enabled,v.mode,v.start,v.end,v.density,v.color);}
template<class A>void Fields(A&a,gpu::FragmentState&v){a(v.fog,v.alpha_test_enabled,v.alpha_reference_unorm8,v.alpha_compare,v.shadow_compare,v.specular_enabled,v.texture_factor,v.bump,v.bump_luma);if(a.version>=5)a(v.fog_equation,v.fog_input,v.fog_final,v.fog_reserved);else if(v.fog_equation!=gpu::FogEquation::ApiParameters||v.fog_final!=gpu::FogFinal::Inherit)throw std::invalid_argument("Native fog requires frame archive v5");if(v.fog_equation>gpu::FogEquation::AbsoluteExponentialSquared||v.fog_input>gpu::FogInput::Attribute||v.fog_final>gpu::FogFinal::FogDiffuseSpecular||v.fog_reserved)throw std::invalid_argument("Invalid archived native fog");}
template<class A>void Fields(A&a,gpu::TransformState&v){a(v.view,v.projection,v.texture,v.world);}
template<class A>void Fields(A&a,gpu::Material&v){a(v.diffuse,v.ambient,v.specular,v.emissive,v.power);}
template<class A>void Fields(A&a,gpu::Light&v){a(v.type,v.diffuse,v.specular,v.ambient,v.position,v.direction,v.range,v.falloff,v.attenuation,v.theta,v.phi);}
template<class A>void Fields(A&a,gpu::TextureCoordinates&v){a(v.set,v.generation,v.transform_components,v.projected,v.input_components);}
template<class A>void Fields(A&a,gpu::FixedVertexControls&v){a(v.lighting,v.specular,v.local_viewer,v.normalize_normals,v.diffuse,v.specular_material,v.ambient_material,v.emissive,v.ambient,v.texture);if(a.version>=10)a(v.vertex_blend);else if(v.vertex_blend)throw std::invalid_argument("Vertex blending requires frame archive v10");if(v.vertex_blend>6)throw std::invalid_argument("Invalid archived vertex blend mode");}
template<class A>void Fields(A&a,gpu::PixelControls&v){a(v.shading,v.two_sided_lighting,v.alpha_kill_mask);}
template<class A>void Fields(A&a,gpu::SurfaceClip&v){a(v.x,v.y,v.w,v.h,v.enabled);if(a.version>=9)a(v.samples.x,v.samples.y);else if(v.samples!=gpu::SampleScale{})throw std::invalid_argument("Multisampled targets require frame archive v9");}
template<class A>void Fields(A&a,gpu::State&v){a(v.pixel_texture,v.controls,v.pipeline,v.pipeline_dynamic,v.samplers,v.vsc,v.psc,v.viewport,v.scissor_count,v.scissor_exclusive,v.scissors,v.transforms,v.material,v.lights,v.light_enable,v.ss_offset_x,v.ss_offset_y,v.zscale,v.fragment,v.fixed_vertex,v.pixel_controls);if(a.version>=2)a(v.surface_clip);}
template<class A>void Fields(A&a,gpu::Assembled&v){a(v.vertices,v.indices,v.regs,v.vertex_count,v.topology,v.strip,v.pretransformed,v.decode,v.elements,v.buffer_count,v.index16,v.index_count,v.draw_count,v.base_vertex);if(a.version>=4)a(v.native_fetch);else if(v.native_fetch)throw std::invalid_argument("Packed geometry requires frame archive v4");}

template<class T>struct Array:std::false_type{};
template<class T,size_t N>struct Array<std::array<T,N>>:std::true_type{};
template<class T>struct Vector:std::false_type{};
template<class T>struct Vector<std::vector<T>>:std::true_type{};
// Version3 reuses exact earlier byte blobs. Bounded metadata and backward-only
// references; encoded and decoded byte budgets remain unchanged.
inline constexpr uint32_t BlobReferenceBit=0x80000000u,MaxBlobReferences=8192;
inline uint64_t Checksum(std::span<const uint8_t>bytes);
class Writer {
    struct BlobEntry {uint64_t hash=0;size_t offset=0,size=0;uint32_t index=0;bool valid=false;};
    struct BlobCache {std::array<BlobEntry,1024>slots{};uint32_t count=0;};
    std::unique_ptr<BlobCache>blob_cache_;
public:
    uint32_t version=2;
    std::vector<uint8_t> bytes;size_t limit;
    explicit Writer(size_t maximum):limit(maximum){}
    void Raw(std::span<const uint8_t> data){if(data.size()>limit||bytes.size()>limit-data.size())throw std::length_error("Frame archive byte limit");bytes.insert(bytes.end(),data.begin(),data.end());}
    template<class T>void Value(const T&v){
        if constexpr(std::is_same_v<T,bool>)Value(uint8_t(v));
        else if constexpr(std::is_enum_v<T>)Value(std::underlying_type_t<T>(v));
        else if constexpr(std::is_integral_v<T>){auto n=std::bit_cast<std::make_unsigned_t<T>>(v);for(size_t i=0;i<sizeof(T);++i){const uint8_t b=uint8_t(n>>(8*i));Raw({&b,1});}}
        else if constexpr(std::is_same_v<T,float>){static_assert(sizeof(float)==4&&std::numeric_limits<float>::is_iec559);Value(std::bit_cast<uint32_t>(v));}
        else if constexpr(Array<T>::value){for(const auto&x:v)Value(x);}
        else if constexpr(Vector<T>::value){Count(v.size());for(const auto&x:v)Value(x);}
        else{auto copy=v;Fields(*this,copy);}
    }
    template<class...T>void operator()(const T&...values){(Value(values),...);}
    void Count(size_t n){if(n>UINT32_MAX)throw std::length_error("Frame archive count overflow");Value(uint32_t(n));}
    void Blob(std::span<const uint8_t>v){
        if(version<3||v.empty()){Count(v.size());Raw(v);return;}
        if(v.size()>=BlobReferenceBit)throw std::length_error("Frame archive blob size overflow");
        if(!blob_cache_)blob_cache_=std::make_unique<BlobCache>();
        const auto hash=Checksum(v); // fixed algorithm;archive bytes do not depend on the standard library
        auto&entry=blob_cache_->slots[hash%blob_cache_->slots.size()];
        if(entry.valid&&entry.hash==hash&&entry.size==v.size()&&std::equal(v.begin(),v.end(),bytes.begin()+entry.offset)){
            Value(BlobReferenceBit|entry.index);return;
        }
        Count(v.size());const auto offset=bytes.size();Raw(v);
        if(blob_cache_->count<MaxBlobReferences)entry={hash,offset,v.size(),blob_cache_->count++,true};
    }
};
class Reader {
    std::span<const uint8_t> bytes_;size_t at_=0,allocated_=0,limit_;
    std::vector<std::span<const uint8_t>>blob_references_;
public:
    uint32_t version=2;
    Reader(std::span<const uint8_t>bytes,size_t limit):bytes_(bytes),limit_(limit){}
    size_t Remaining()const{return bytes_.size()-at_;}
    std::span<const uint8_t>Raw(size_t n){if(n>Remaining())throw std::invalid_argument("Truncated frame archive");auto out=bytes_.subspan(at_,n);at_+=n;return out;}
    uint32_t Count(uint32_t cap=UINT32_MAX){uint32_t n;Value(n);if(n>cap)throw std::length_error("Frame archive count limit");return n;}
    void Allocate(size_t n){if(n>limit_||allocated_>limit_-n)throw std::length_error("Frame archive decoded byte limit");allocated_+=n;}
    template<class T>void Value(T&v){
        if constexpr(std::is_same_v<T,bool>){uint8_t n;Value(n);if(n>1)throw std::invalid_argument("Invalid frame archive boolean");v=n!=0;}
        else if constexpr(std::is_enum_v<T>){std::underlying_type_t<T> n;Value(n);v=T(n);}
        else if constexpr(std::is_integral_v<T>){auto data=Raw(sizeof(T));std::make_unsigned_t<T> n=0;for(size_t i=0;i<sizeof(T);++i)n|=std::make_unsigned_t<T>(data[i])<<(8*i);v=std::bit_cast<T>(n);}
        else if constexpr(std::is_same_v<T,float>){uint32_t n;Value(n);v=std::bit_cast<float>(n);}
        else if constexpr(Array<T>::value){for(auto&x:v)Value(x);}
        else if constexpr(Vector<T>::value){auto n=Count();if(n>Remaining())throw std::length_error("Frame archive vector exceeds input");if(n>limit_/sizeof(typename T::value_type))throw std::length_error("Frame archive vector overflow");Allocate(size_t(n)*sizeof(typename T::value_type));v.resize(n);for(auto&x:v)Value(x);}
        else Fields(*this,v);
    }
    template<class...T>void operator()(T&...values){(Value(values),...);}
    std::vector<uint8_t> Blob(){
        const auto n=Count();std::span<const uint8_t>data;
        if(version>=3&&(n&BlobReferenceBit)){
            const auto index=n&~BlobReferenceBit;
            if(index>=blob_references_.size())throw std::invalid_argument("Invalid forward frame blob reference");
            data=blob_references_[index];Allocate(data.size());
        }else{
            data=Raw(n);Allocate(n);
            if(version>=3&&n&&blob_references_.size()<MaxBlobReferences){Allocate(sizeof(data));blob_references_.push_back(data);}
        }
        return {data.begin(),data.end()};
    }
};
inline uint64_t Checksum(std::span<const uint8_t>bytes){uint64_t hash=1469598103934665603ull;for(auto b:bytes)hash=(hash^b)*1099511628211ull;return hash;}
} // namespace archive_detail

class RenderArchive {
    using Writer=archive_detail::Writer;using Reader=archive_detail::Reader;
    static void Snapshot(Writer&w,const std::shared_ptr<const TargetSnapshot>&p){
        w(bool(p));
        if (!p) return;
        if (w.version < 8 && IsFloatingDepthSnapshot(p->Description().format))
            throw std::invalid_argument("Floating-depth snapshot requires frame archive v8");
        w(p->Description());
        for (unsigned n=0;n<2;++n) w.Blob(p->Plane(n));
    }
    static std::shared_ptr<const TargetSnapshot>Snapshot(Reader&r,size_t limit){bool present;r(present);if(!present)return {};TargetSnapshotDescription d;r(d);if(r.version<8&&IsFloatingDepthSnapshot(d.format))throw std::invalid_argument("Floating-depth snapshot requires frame archive v8");const auto sizes=TargetSnapshot::PlaneBytes(d);std::array<std::vector<uint8_t>,2>planes;for(unsigned n=0;n<2;++n){planes[n]=r.Blob();if(planes[n].size()!=sizes[n])throw std::invalid_argument("Archive target plane length differs");}return std::make_shared<const TargetSnapshot>(d,std::move(planes),limit);}
    static void Programs(Writer&w,const gpu::State&s){
        w(s.vs->native_layout->Description());w(bool(s.vs->native_program));if(s.vs->native_program){w.Count(s.vs->native_program->Size());for(size_t i=0;i<s.vs->native_program->Size();++i)w(s.vs->native_program->Read(i));}
        w(bool(s.ps));if(s.ps)w(s.ps->native_combiner->Description());w(bool(s.fixed_pixel));if(s.fixed_pixel)w(s.fixed_pixel->Description());
    }
    static void Programs(Reader&r,gpu::State&s){
        auto vs=std::make_shared<gpu::VertexShader>();gpu::VertexLayoutDescription layout;r(layout);vs->native_layout=gpu::CreateVertexLayout(layout);bool present;r(present);
        if(present){auto n=r.Count(4096);r.Allocate(size_t(n)*sizeof(gpu::VertexInstruction));std::vector<gpu::VertexInstruction>code(n);for(auto&i:code)r(i);vs->native_program=gpu::CreateNativeVertexProgram(code);}s.vs=std::move(vs);
        r(present);if(present){gpu::PixelCombinerDescription d;r(d);auto ps=std::make_shared<gpu::PixelShader>();ps->native_combiner=gpu::CreateNativePixelCombiner(d);s.ps=std::move(ps);}
        r(present);if(present){gpu::FixedPixelDescription d;r(d);s.fixed_pixel=gpu::CreateFixedPixelProgram(d);}
    }
    // Archives store native vectors and input spans separately. Reconnect an
    // exact owned prefix after full byte equality,without serialized pointers.
    // Different bytes keep independent storage;offset searches are not needed.
    template<class T>static const uint8_t* GeometryBytes(std::span<const uint8_t>bytes,const std::vector<T>&owned){
        const auto*data=reinterpret_cast<const uint8_t*>(owned.data());
        return bytes.size()<=owned.size()*sizeof(T)&&std::equal(bytes.begin(),bytes.end(),data)?data:bytes.data();
    }
public:
    struct Frame {std::shared_ptr<RenderRecord>record;std::vector<std::shared_ptr<const TargetSnapshot>>expected;};
    static constexpr size_t MaxBytes=64u*1024*1024;
    // Read-only input inspection of a loaded capture. No GPU replay or assets exported.
    template<class Visitor>static void VisitInputs(const Frame&frame,Visitor&&visitor){
        if(!frame.record||!frame.record->sealed_)throw std::invalid_argument("Input inspection requires a sealed frame");
        for(const auto&operation:frame.record->operations_)if(const auto*draw=std::get_if<RenderRecord::Draw>(&operation)){
            const auto&record=*draw->record;
            visitor(record.payload_->state.vs->native_layout->Description(),record.geometry_->View(),record.shader_count_);
        }
    }

    // Views are borrowed from the sealed frame for the duration of the callback.
    template<class Visitor>
    static void VisitInputPrograms(const Frame& frame, Visitor&& visitor) {
        if (!frame.record || !frame.record->sealed_)
            throw std::invalid_argument("Input inspection requires a sealed frame");

        for (const auto& operation : frame.record->operations_) {
            if (const auto* draw = std::get_if<RenderRecord::Draw>(&operation)) {
                const auto& record = *draw->record;
                const auto& shader = *record.payload_->state.vs;
                visitor(shader.native_layout->Description(), record.geometry_->View(),
                        shader.native_program.get());
            }
        }
    }

    static std::vector<uint8_t>Encode(const RenderRecord&record,const std::vector<std::shared_ptr<const TargetSnapshot>>&expected,size_t limit=MaxBytes,uint32_t version=3){
        bool fetched=false;for(const auto&op:record.operations_)if(const auto*draw=std::get_if<RenderRecord::Draw>(&op))fetched|=draw->record->geometry_->View().native_fetch;
        if(fetched&&version==3)version=4;
        bool fog=false;for(const auto&op:record.operations_)if(const auto*draw=std::get_if<RenderRecord::Draw>(&op)){const auto&s=draw->record->payload_->state.fragment;fog|=s.fog_equation!=gpu::FogEquation::ApiParameters||s.fog_final!=gpu::FogFinal::Inherit;}
        if(fog&&(version==3||version==4))version=5;
        if((!record.visibility_states_.empty()||record.flushes_)&&(version>=3&&version<=5))version=6;
        bool explicit_modes=false;for(const auto&op:record.operations_)if(const auto*draw=std::get_if<RenderRecord::Draw>(&op)){const auto&ps=draw->record->payload_->state.ps;explicit_modes|=ps&&ps->native_combiner&&!ps->native_combiner->Description().adjust_texture_modes;}
        if(explicit_modes&&version>=3&&version<=6)version=7;
        const auto typed = [](const auto& snapshot) { return snapshot && IsFloatingDepthSnapshot(snapshot->Description().format); };
        bool floating_depth = false;
        for (const auto& target : record.targets_) floating_depth |= typed(target.snapshot);
        for (const auto& image : record.held_images_)
            floating_depth |= image->View().description.shadow == gpu::kF24ShadowDepth;
        for (const auto& op : record.operations_) {
            if (const auto* draw = std::get_if<RenderRecord::Draw>(&op))
                for (const auto& image : draw->record->payload_->state.images)
                    floating_depth |= image.description.shadow == gpu::kF24ShadowDepth;
        }
        if (floating_depth && version >= 3 && version < 8) version = 8;
        for (const auto& op : record.operations_)
            if (const auto* draw = std::get_if<RenderRecord::Draw>(&op);
                draw && version >= 3 && draw->record->payload_->state.surface_clip.samples != gpu::SampleScale{}) version = 9;
        for (const auto& op : record.operations_)
            if (const auto* draw = std::get_if<RenderRecord::Draw>(&op);
                draw && version >= 3 && draw->record->payload_->state.fixed_vertex.vertex_blend) version = 10;
        if(version<2||version>10||((!record.visibility_states_.empty()||record.flushes_)&&version<6)||!record.sealed_||expected.size()!=record.targets_.size()||limit>MaxBytes)throw std::invalid_argument("Frame archive requires sealed history and every final target");
        Writer w(limit);w.version=version;w.Count(record.held_images_.size());std::unordered_map<const ImageRecord*,uint32_t>images;
        for(size_t i=0;i<record.held_images_.size();++i){const auto&image=record.held_images_[i];images.emplace(image.get(),uint32_t(i+1));const auto&v=image->View();w(v.description,v.identity,v.revision);w.Blob(v.bytes);}
        w.Count(record.targets_.size());for(size_t i=0;i<record.targets_.size();++i){const auto&t=record.targets_[i];w(t.description,t.depth,t.initial.colour,t.initial.depth,t.initial.stencil);Snapshot(w,t.snapshot);if(!expected[i])throw std::invalid_argument("Missing archive final target");
            if ((typed(t.snapshot) || typed(expected[i])) &&
                (!t.snapshot || t.snapshot->Description() != expected[i]->Description()))
                throw std::invalid_argument("Floating-depth archive final layout differs");
            Snapshot(w,expected[i]);}
        w.Count(record.operations_.size());
        for(const auto&op:record.operations_)std::visit([&](const auto&v){using T=std::decay_t<decltype(v)>;
            if constexpr(std::is_same_v<T,RenderRecord::ClearRecord>){w(uint8_t(1),v.rt,v.zs,v.viewport,v.rects,v.flags,v.colour,v.stencil,v.z);}
            else if constexpr(std::is_same_v<T,RenderRecord::CopyRecord>){w(uint8_t(2),v.source,v.destination,v.rects,v.points,v.behaviour);}
            else if constexpr(std::is_same_v<T,RenderRecord::WriteRecord>){w(uint8_t(4),v.target);Snapshot(w,v.snapshot);}
            else if constexpr(std::is_same_v<T,RenderRecord::VisibilityRecord>)w(uint8_t(5),v.action,v.token,bool(v.samples),v.samples.value_or(0));
            else if constexpr(std::is_same_v<T,RenderRecord::FlushRecord>)w(uint8_t(6));
            else{
                const auto&draw=*v.record;const auto&s=draw.payload_->state;w(uint8_t(3),v.rt,v.zs,v.sampled,draw.shader_count_,s);Programs(w,s);
                for(size_t stage=0;stage<4;++stage){uint32_t id=draw.payload_->images[stage]?images.at(draw.payload_->images[stage].get()):0;w(id);if(v.sampled[stage])w(s.images[stage].description);}
                const auto&mesh=draw.geometry_->View();w(mesh);for(unsigned i=0;i<mesh.buffer_count;++i){w(mesh.buffers[i].stride);w.Blob({mesh.buffers[i].src,mesh.buffers[i].bytes});}
                const size_t index_bytes=size_t(mesh.index_count)*(mesh.index16?2u:4u);w.Blob({static_cast<const uint8_t*>(mesh.index_src),index_bytes});
            }
        },op);
        Writer header(28);const std::array<uint8_t,8>magic{'T','R','F','R','A','M','E',0};header.Raw(magic);header(version,uint64_t(w.bytes.size()),archive_detail::Checksum(w.bytes));header.bytes.insert(header.bytes.end(),w.bytes.begin(),w.bytes.end());return std::move(header.bytes);
    }
    static Frame Decode(std::span<const uint8_t>file,size_t limit=MaxBytes){
        if(limit>MaxBytes||file.size()>limit+28)throw std::length_error("Frame archive file limit");Reader h(file,limit);const std::array<uint8_t,8>magic{'T','R','F','R','A','M','E',0};auto bytes=h.Raw(8);if(!std::equal(magic.begin(),magic.end(),bytes.begin()))throw std::invalid_argument("Not a native frame archive");uint32_t version;uint64_t length,checksum;h(version,length,checksum);if(version<1||version>10||length!=h.Remaining())throw std::invalid_argument("Unsupported version or frame archive size");auto payload=h.Raw(h.Remaining());if(archive_detail::Checksum(payload)!=checksum)throw std::invalid_argument("Frame archive checksum mismatch");Reader r(payload,limit);r.version=version;Frame frame;frame.record=std::make_shared<RenderRecord>(limit);auto&record=*frame.record;
        std::vector<std::shared_ptr<const ImageRecord>>images(1);auto image_count=r.Count(65536);r.Allocate(size_t(image_count)*sizeof(std::shared_ptr<const ImageRecord>));
        for(uint32_t i=0;i<image_count;++i){gpu::ImageView v;r(v.description,v.identity,v.revision);auto data=r.Blob();v.bytes=data;auto owned=CaptureCpuImage(v,{},v.identity,v.revision,limit);if(owned->Bytes()!=data.size())throw std::invalid_argument("Archive image has trailing bytes");images.push_back(std::move(owned));}
        auto target_count=r.Count(128);for(uint32_t i=0;i<target_count;++i){gpu::SurfaceDescription d;bool depth;RenderRecord::InitialClear initial;r(d,depth,initial.colour,initial.depth,initial.stencil);auto snapshot=Snapshot(r,limit),expected=Snapshot(r,limit);if(!expected||expected->Description().logical_width!=d.width||expected->Description().logical_height!=d.height||depth!=IsDepthSnapshot(expected->Description().format))throw std::invalid_argument("Invalid archive final target");
            if ((IsFloatingDepthSnapshot(expected->Description().format) ||
                 (snapshot && IsFloatingDepthSnapshot(snapshot->Description().format))) &&
                (!snapshot || snapshot->Description() != expected->Description()))
                throw std::invalid_argument("Floating-depth archive final layout differs");record.AddTarget(d,depth,initial,std::move(snapshot));frame.expected.push_back(std::move(expected));}
        auto operation_count=r.Count(32768);for(uint32_t i=0;i<operation_count;++i){uint8_t tag;r(tag);
            if(tag==1){RenderRecord::ClearRecord v;r(v.rt,v.zs,v.viewport,v.rects,v.flags,v.colour,v.stencil,v.z);record.Clear(v.rt,v.zs,v.viewport,v.rects,v.flags,v.colour,v.z,v.stencil);}
            else if(tag==2){RenderRecord::CopyRecord v;r(v.source,v.destination,v.rects,v.points,v.behaviour);record.Copy(v.source,v.destination,{v.rects,v.points,v.behaviour});}
            else if(tag==4){uint32_t target;r(target);record.WriteSnapshot(target,Snapshot(r,limit));}
            else if(tag==5&&version>=6){
                RenderRecord::VisibilityAction action;uint32_t token,samples;bool expected;r(action,token,expected,samples);
                if(!expected&&samples)throw std::invalid_argument("Unexpected archived visibility sample value");
                if(action==RenderRecord::VisibilityAction::Begin||action==RenderRecord::VisibilityAction::BeginFragment){if(expected||record.BeginVisibility(action==RenderRecord::VisibilityAction::BeginFragment)!=token)throw std::invalid_argument("Archived visibility Begin identity differs");}
                else if(action==RenderRecord::VisibilityAction::End||action==RenderRecord::VisibilityAction::EndFragment){if(expected||record.EndVisibility(action==RenderRecord::VisibilityAction::EndFragment)!=token)throw std::invalid_argument("Archived visibility End identity differs");}
                else if(action==RenderRecord::VisibilityAction::Complete)record.CompleteVisibility(token,expected?std::optional<uint32_t>(samples):std::nullopt);
                else if(action==RenderRecord::VisibilityAction::Observe)record.ObserveVisibility(token,expected?std::optional<uint32_t>(samples):std::nullopt);
                else if(action==RenderRecord::VisibilityAction::Defer)record.DeferVisibility(token,expected?std::optional<uint32_t>(samples):std::nullopt);
                else throw std::invalid_argument("Unknown archived visibility action");
            }
            else if(tag==6&&version>=6)record.Flush();
            else if(tag==3){
                uint32_t rt,zs,count;RenderRecord::StageTargets sampled;gpu::State state;r(rt,zs,sampled,count,state);Programs(r,state);
                auto target=[&](uint32_t id){return id?RenderRecord::Surface(record.Required(id),record.Required(id).description.identity):gpu::Surface{};};state.rt=target(rt);state.zs=target(zs);DrawRecord::Images owners;
                for(size_t stage=0;stage<4;++stage){auto id=r.Count(uint32_t(images.size()-1));if(sampled[stage]){if(id)throw std::invalid_argument("Archive stage has CPU and GPU input");auto&t=state.images[stage];r(t.description);t.identity=record.Required(sampled[stage]).description.identity;t.reader=TargetImageSource();}else if(id){owners[stage]=images[id];state.images[stage]=images[id]->View();}}
                gpu::Assembled mesh;r(mesh);if(mesh.buffer_count>16)throw std::invalid_argument("Archive geometry buffer count");std::array<std::vector<uint8_t>,16>buffers;
                for(unsigned b=0;b<mesh.buffer_count;++b){r(mesh.buffers[b].stride);buffers[b]=r.Blob();mesh.buffers[b].src=GeometryBytes(buffers[b],mesh.vertices);mesh.buffers[b].bytes=uint32_t(buffers[b].size());}
                auto indices=r.Blob();if(indices.size()!=uint64_t(mesh.index_count)*(mesh.index16?2u:4u))throw std::invalid_argument("Archive index length differs");mesh.index_src=indices.empty()?nullptr:GeometryBytes(indices,mesh.indices);record.Capture(rt,zs,state,mesh,count,std::move(owners),sampled);
            }else throw std::invalid_argument("Unknown native frame operation");
        }
        if(r.Remaining())throw std::invalid_argument("Trailing native frame bytes");record.Seal();return frame;
    }
    static void Save(const std::filesystem::path&path,const RenderRecord&record,const std::vector<std::shared_ptr<const TargetSnapshot>>&expected){
        const auto temporary=std::filesystem::path(path.wstring()+L".tmp");if(std::filesystem::exists(path)||std::filesystem::exists(temporary))throw std::invalid_argument("Frame archive output already exists");auto bytes=Encode(record,expected);std::ofstream out(temporary,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();if(!out)throw std::runtime_error("Frame archive write failed");std::filesystem::rename(temporary,path);
    }
    static Frame Load(const std::filesystem::path&path){auto size=std::filesystem::file_size(path);if(size>MaxBytes+28)throw std::length_error("Frame archive file limit");std::ifstream in(path,std::ios::binary);std::vector<uint8_t>bytes(size);in.read(reinterpret_cast<char*>(bytes.data()),bytes.size());if(!in||in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Frame archive read changed or failed");return Decode(bytes);}
};
} // namespace temp_recomp
