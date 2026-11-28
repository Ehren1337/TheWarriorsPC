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
// Pipeline ownership adapted from the project's bundled D3D12 renderer.
#pragma once

#include "d3d12_draw_pipeline.h"
#include "pipeline_cache_key.h"

#include <d3d12.h>
#include <unordered_map>
#include <wrl/client.h>

namespace temp_recomp {

struct D3D12PipelineCreation {
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
    HRESULT status = E_PENDING;
};

// Shader bytecode remains owned by the caller through synchronous creation.
inline D3D12PipelineCreation CreateD3D12DrawPipeline(
    ID3D12Device& device, const D3D12DrawPipelineKey& key, ID3D12RootSignature* root,
    D3D12_SHADER_BYTECODE vertex, D3D12_SHADER_BYTECODE pixel, D3D12_SHADER_BYTECODE line_geometry = {},
    D3D12_INDEX_BUFFER_STRIP_CUT_VALUE restart = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED) {
    D3D12_INPUT_ELEMENT_DESC elements[16];
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.InputLayout = {elements, FillInputLayout(key, elements)};
    FillD3D12DrawPipeline(key, root, vertex, pixel, desc);
    desc.IBStripCutValue = restart;
    if (key.scaled_line) {
        if (!line_geometry.pShaderBytecode || !line_geometry.BytecodeLength) return {{}, E_INVALIDARG};
        desc.GS = line_geometry;
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    }
    D3D12PipelineCreation result;
    result.status = device.CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&result.pipeline));
    return result;
}

// The renderer serializes lookups and owns the matching device. Pipelines stay
// alive in this owner until the renderer drains the queue and is destroyed.
template<class Descriptor>
class D3D12GraphicsPipelines {
    using Key = PipelineCacheKey<Descriptor>;
    using Pipeline = Microsoft::WRL::ComPtr<ID3D12PipelineState>;
    std::unordered_map<Key, Pipeline, typename Key::Hash, typename Key::Equal> pipelines_;
    Descriptor last_key_;
    ID3D12PipelineState* last_ = nullptr;

public:
    D3D12GraphicsPipelines() = default;
    D3D12GraphicsPipelines(const D3D12GraphicsPipelines&) = delete;
    D3D12GraphicsPipelines& operator=(const D3D12GraphicsPipelines&) = delete;

    size_t size() const noexcept { return pipelines_.size(); }

    template<class Digest, class Create, class Selected>
    ID3D12PipelineState* FindOrCreate(const Descriptor& descriptor, Digest digest, Create create,
                                     Selected selected) {
        if (last_ && std::memcmp(&last_key_, &descriptor, sizeof(descriptor)) == 0)
            return last_;

        const auto remember = [&](ID3D12PipelineState* pipeline) {
            if (pipeline) {
                std::memcpy(&last_key_, &descriptor, sizeof(descriptor));
                last_ = pipeline;
                selected();
            }
            return pipeline;
        };
        const typename Key::View key{descriptor, digest(descriptor)};
        auto it = pipelines_.find(key);
        if (it != pipelines_.end()) return remember(it->second.Get());

        auto creation = create();
        // Shader preparation or GPU memory pressure can resolve on a later draw.
        if (creation.status == E_PENDING || creation.status == E_OUTOFMEMORY) return nullptr;
        if (FAILED(creation.status)) {
            pipelines_.try_emplace(Key(key));
            return nullptr;
        }
        if (!creation.pipeline) return nullptr;
        return remember(pipelines_.try_emplace(Key(key), std::move(creation.pipeline)).first->second.Get());
    }
};

} // namespace temp_recomp

