// Native D3D12 command-list state only. No game state, images or GPU allocations.
#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <cstring>
namespace temp_recomp {
class D3D12DrawBindings {
    bool enabled_=false,viewport_valid_=false,scissor_valid_=false,blend_valid_=false,stencil_valid_=false,topology_valid_=false,pso_valid_=false;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pso_;
    D3D12_VIEWPORT viewport_{};
    D3D12_RECT scissor_{};
    std::array<float,4> blend_{};
    UINT stencil_=0;
    D3D12_PRIMITIVE_TOPOLOGY topology_{};
    std::array<D3D12_GPU_DESCRIPTOR_HANDLE,16> tables_{};
    uint32_t table_valid_=0;
    D3D12_GPU_VIRTUAL_ADDRESS vertex_constants_=0, draw_constants_=0;
    void* boundary_context_ = nullptr;
    void (*boundary_)(void*) = nullptr;

    void BeforeChange() {
        if (boundary_) boundary_(boundary_context_);
    }
public:
    // Deferred draws consume the currently bound state before it changes.
    void SetBoundary(void* context, void (*callback)(void*)) noexcept {
        boundary_context_ = context;
        boundary_ = callback;
    }
    // Call after every command-list reset, external renderer, or extension change.
    void Reset(bool enabled) {
        enabled_ = enabled;
        viewport_valid_ = scissor_valid_ = blend_valid_ = stencil_valid_ = topology_valid_ = false;
        InvalidatePipeline();
        InvalidateTables();
    }

    // Known image compute recordings replace the shared PSO. Their root
    // arguments are separate from the graphics root, and heap swaps have
    // their own invalidation path.
    void InvalidatePipeline() noexcept {
        pso_valid_ = false;
        pso_.Reset();
    }
    // Root signature/descriptor heap changes make cached table bindings unusable.
    void InvalidateTables(){table_valid_=0;InvalidateConstants();}
    void InvalidateConstants(){vertex_constants_=draw_constants_=0;}
    template<class List>
    void Constants(List* list,D3D12_GPU_VIRTUAL_ADDRESS vertex,
                   D3D12_GPU_VIRTUAL_ADDRESS draw,bool allow_reuse) {
        if (!enabled_ || !allow_reuse) {
            BeforeChange();
            list->SetGraphicsRootConstantBufferView(0,vertex);
            list->SetGraphicsRootConstantBufferView(1,draw);
            InvalidateConstants();
            return;
        }
        const bool vertex_changed = !vertex || vertex_constants_ != vertex;
        const bool draw_changed = !draw || draw_constants_ != draw;
        if (vertex_changed || draw_changed) BeforeChange();
        if (vertex_changed) list->SetGraphicsRootConstantBufferView(0,vertex);
        if (draw_changed) list->SetGraphicsRootConstantBufferView(1,draw);
        vertex_constants_=vertex;
        draw_constants_=draw;
    }
    template<class List> void Pipeline(List*list,ID3D12PipelineState*pso){
        if(enabled_&&pso_valid_&&pso_.Get()==pso)return;
        BeforeChange();
        list->SetPipelineState(pso);if(enabled_){pso_=pso;pso_valid_=true;}
    }
    template<class List> void Viewports(List*list,UINT count,const D3D12_VIEWPORT*values){
        if(enabled_&&count==1&&viewport_valid_&&!std::memcmp(&viewport_,values,sizeof(viewport_)))return;
        BeforeChange();
        list->RSSetViewports(count,values);viewport_valid_=enabled_&&count==1;if(viewport_valid_)viewport_=*values;
    }
    template<class List> void Scissors(List*list,UINT count,const D3D12_RECT*values){
        if(enabled_&&count==1&&scissor_valid_&&!std::memcmp(&scissor_,values,sizeof(scissor_)))return;
        BeforeChange();
        list->RSSetScissorRects(count,values);scissor_valid_=enabled_&&count==1;if(scissor_valid_)scissor_=*values;
    }
    template<class List> void Blend(List*list,const float*values){
        const std::array<float,4> defaults{1,1,1,1};if(!values)values=defaults.data();
        if(enabled_&&blend_valid_&&!std::memcmp(blend_.data(),values,sizeof(blend_)))return;
        BeforeChange();
        list->OMSetBlendFactor(values);blend_valid_=enabled_;if(blend_valid_)std::memcpy(blend_.data(),values,sizeof(blend_));
    }
    template<class List> void Stencil(List*list,UINT value){
        if(enabled_&&stencil_valid_&&stencil_==value)return;
        BeforeChange();
        list->OMSetStencilRef(value);stencil_valid_=enabled_;stencil_=value;
    }
    template<class List> void Topology(List*list,D3D12_PRIMITIVE_TOPOLOGY value){
        if(enabled_&&topology_valid_&&topology_==value)return;
        BeforeChange();
        list->IASetPrimitiveTopology(value);topology_valid_=enabled_;topology_=value;
    }
    template<class List> void Table(List*list,UINT index,D3D12_GPU_DESCRIPTOR_HANDLE value){
        if(enabled_&&index<tables_.size()&&(table_valid_&(1u<<index))&&tables_[index].ptr==value.ptr)return;
        BeforeChange();
        list->SetGraphicsRootDescriptorTable(index,value);
        if(enabled_&&index<tables_.size()){tables_[index]=value;table_valid_|=1u<<index;}
    }
};
static_assert(sizeof(D3D12DrawBindings)<=256);
} // namespace temp_recomp
