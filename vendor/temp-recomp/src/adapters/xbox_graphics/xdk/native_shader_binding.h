#pragma once
#include "gpu/state.h"
#include "vertex_program_store.h"
#include <stdexcept>
#include <utility>

namespace xdk {
// Source API adapter. Program slots own immutable semantic programs;declarations
// and already queued wrappers never change when a later load overlaps them.
template<size_t Slots>class NativeShaderBindings {
    temp_recomp::NativeVertexProgramStore<Slots>programs_;
    // basis_ is the declaration selected_ was made from; Declare() changes only declaration_.
    std::shared_ptr<gpu::VertexShader>declaration_,selected_,basis_;
    size_t entry_=0;bool active_=false,fragments_pending_=false;
    std::shared_ptr<gpu::VertexShader> Compose(const std::shared_ptr<gpu::VertexShader>&decl,
        std::shared_ptr<const gpu::VertexProgram>program){
        if(!decl)throw std::logic_error("Native shader selection has no declaration");
        if(selected_&&decl==basis_&&selected_->native_program==program)return selected_;
        if(decl->native_program==program)return decl;
        // The composed native view has no source-program mirror. Copy only
        // fields retained by the view,without an unused program allocation or
        // a transient reference to the program that is being replaced.
        auto view=std::make_shared<gpu::VertexShader>();
        view->native_layout=decl->native_layout;view->handle=decl->handle;
        view->decl=decl->decl;view->hash=decl->hash;
        view->inputs=decl->inputs;view->stream_stride=decl->stream_stride;
        view->constants=decl->constants;
        view->native_program=std::move(program);view->program_type=0x2078;return view;
    }
public:
    void Reset(){programs_.Reset();declaration_.reset();selected_.reset();basis_.reset();entry_=0;active_=false;fragments_pending_=false;}
    // A packet train may leave an incomplete program between uploads. Defer
    // snapshotting until its draw/selection boundary;older queued owners persist.
    void LoadFragment(size_t first,std::shared_ptr<const gpu::VertexProgram>program){
        if(programs_.Load(first,std::move(program)))fragments_pending_=true;
    }
    template<class Factory>bool PublishFragments(Factory&&factory){
        if(!fragments_pending_)return false;
        if(active_){selected_=Compose(declaration_,programs_.Snapshot(entry_,factory));basis_=declaration_;}
        fragments_pending_=false;return active_;
    }
    template<class Factory>std::shared_ptr<const gpu::VertexProgram> ProgramAt(size_t first,Factory&&factory){
        return programs_.Snapshot(first,std::forward<Factory>(factory));
    }
    const std::shared_ptr<gpu::VertexShader>& Selected()const{return selected_;}
    const std::shared_ptr<gpu::VertexShader>& Declaration()const{return declaration_;}
    bool Active()const{return active_;}
    size_t Entry()const{return entry_;}
    template<class Factory>std::shared_ptr<gpu::VertexShader> SetProgram(std::shared_ptr<gpu::VertexShader>source,Factory&&factory){
        if(!source||(source->program_type&&source->program_type!=0x2078))throw std::invalid_argument("Native state/read-write vertex programs are unsupported");
        programs_.Load(0,source->native_program);
        return Select(std::move(source),0,factory);
    }
    template<class Factory>void Load(const gpu::VertexShader&source,size_t first,Factory&&factory){
        if(source.native_program&&source.program_type!=0x2078)throw std::invalid_argument("Native state/read-write vertex programs are unsupported");
        programs_.Load(first,source.native_program);
        // Always refresh after a load,including recovery from a failed snapshot
        // factory. Unchanged uploads can reuse the exact selected wrapper.
        if(active_){selected_=Compose(declaration_,programs_.Snapshot(entry_,factory));basis_=declaration_;}
    }
    // Source execution mode is distinct from the host's fixed shader view.
    // A pretransformed fixed shader executes a source system program,while
    // ordinary fixed processing ignores the selected program entry entirely.
    template<class Factory>std::shared_ptr<gpu::VertexShader> Select(std::shared_ptr<gpu::VertexShader>decl,size_t first,Factory&&factory,bool program_mode=true){
        if(!decl)decl=declaration_;
        if(!decl)throw std::logic_error("Native shader selection has no declaration");
        if(decl->program_type&&decl->program_type!=0x2078)throw std::invalid_argument("Native state/read-write declarations are unsupported");
        if(first>=Slots)throw std::out_of_range("Native program entry exceeds slot storage");
        std::shared_ptr<gpu::VertexShader>selected;
        if(program_mode)selected=Compose(decl,programs_.Snapshot(first,factory));
        else{
            // Fixed execution still uses this declaration's input layout,
            // while ignoring its source program. Keep old queued owners intact.
            selected=Compose(decl,{});
        }
        declaration_=std::move(decl);selected_=std::move(selected);basis_=declaration_;entry_=first;active_=program_mode;fragments_pending_=false;return selected_;
    }
    void Fixed(std::shared_ptr<gpu::VertexShader>decl,std::shared_ptr<const gpu::VertexProgram>system={}){
        if(!decl)throw std::logic_error("Native fixed shader selection has no declaration");
        if(system)programs_.Load(0,system);
        auto selected=system?Compose(decl,system):decl;
        declaration_=std::move(decl);selected_=std::move(selected);basis_=declaration_;entry_=0;active_=bool(system);fragments_pending_=false;
    }
    // Only the declaration changes. The next selection composes it with the mode and entry the hardware still has.
    void Declare(std::shared_ptr<gpu::VertexShader>decl){
        if(!decl)throw std::logic_error("Native shader selection has no declaration");
        declaration_=std::move(decl);
    }
    template<class Factory>void UploadSystem(std::shared_ptr<const gpu::VertexProgram>system,Factory&&factory){
        if(!system)throw std::invalid_argument("Native fixed system upload has no program");
        programs_.Load(0,std::move(system));
        // A system upload does not select an entry or change execution mode.
        // Active native programs refresh after an overlapping upload.
        if(active_&&selected_&&selected_->native_program){
            selected_=Compose(declaration_,programs_.Snapshot(entry_,factory));basis_=declaration_;}
    }
};
}
