#pragma once

#include <d3d12.h>
#include <imgui.h>
#include <backends/imgui_impl_dx12.h>

namespace temp_recomp {

// The caller serializes access to the app's ImGui context and detaches only
// after the GPU has finished reading the overlay's resources.
class D3D12UiRenderer {
public:
    D3D12UiRenderer() = default;
    D3D12UiRenderer(const D3D12UiRenderer&) = delete;
    D3D12UiRenderer& operator=(const D3D12UiRenderer&) = delete;

    bool Attach(ID3D12Device* device, int frame_count, DXGI_FORMAT format, ID3D12DescriptorHeap* heap) {
        auto* context = ImGui::GetCurrentContext();
        if (owner_ || !device || !heap || frame_count <= 0 || !context || ImGui::GetIO().BackendRendererUserData)
            return false;
        try {
            if (!ImGui_ImplDX12_Init(device, frame_count, format, heap, heap->GetCPUDescriptorHandleForHeapStart(),
                                     heap->GetGPUDescriptorHandleForHeapStart()))
                return false;
        } catch (...) {
            if (ImGui::GetIO().BackendRendererUserData) ImGui_ImplDX12_Shutdown();
            throw;
        }
        context_ = context;
        owner_ = ImGui::GetIO().BackendRendererUserData;
        return owner_ != nullptr;
    }

    bool Attached() const noexcept { return owner_ != nullptr; }

    void Detach() noexcept {
        if (owner_ && ImGui::GetCurrentContext() == context_ && ImGui::GetIO().BackendRendererUserData == owner_)
            ImGui_ImplDX12_Shutdown();
        context_ = nullptr;
        owner_ = nullptr;
    }

private:
    ImGuiContext* context_ = nullptr;
    void* owner_ = nullptr;
};

}  // namespace temp_recomp
