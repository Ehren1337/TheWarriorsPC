#pragma once

#include "d3d12_geometry_compute.h"
#include "d3d_shader_cache.h"
#include "indexed_packer_shader.h"
#include "ordered_geometry_reservation.h"

#include <new>

namespace temp_recomp {

// Prepare once for a certified row encoding. This uses the same optional
// shader cache and D3D compiler as the rest of the native renderer.
inline HRESULT InitializeD3D12IndexedPacker(D3D12GeometryCompute& kernel,
                                             ID3D12Device* device, IndexedPackerRows rows) {
    if (!device || kernel.ReadyFor(device)) return E_INVALIDARG;
    const auto source=IndexedPackerShader(rows);
    if (source.empty()) return E_INVALIDARG;
    Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
    int compiled=0;
    const auto result=temp_d3d_shader_compile_cached(source.data(),source.size(),"native_indexed_packer",
        "main","cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,
        code.GetAddressOf(),errors.GetAddressOf(),&compiled);
    if (FAILED(result)) return result;
    if (!code || !code->GetBufferSize()) return E_UNEXPECTED;
    return kernel.Initialize(device,{code->GetBufferPointer(),code->GetBufferSize()});
}

// The generated arrays have static storage. Publish only the exact recipe
// paired with the prepared row encoding, after the original link check.
template<class Recipe, class Tail, size_t Count>
class D3D12IndexedPackerLibrary {
    struct Entry {
        const Recipe* recipe = nullptr;
        const Tail* tail = nullptr;
        std::shared_ptr<const D3D12GeometryCompute> kernel;
    };

public:
    template<size_t TailCount>
    void Initialize(ID3D12Device* device, const std::array<Recipe, Count>& recipes,
                    const std::array<Tail, TailCount>& tails) noexcept {
        for (size_t n = 0; n < recipes.size(); ++n) {
            const auto& recipe = recipes[n];
            const Tail* match = nullptr;
            for (const auto& tail : tails) {
                if (tail.producer != recipe.producer || tail.site != recipe.call_site ||
                    tail.entry != recipe.callee) continue;
                if (match) {
                    match = nullptr;
                    break;
                }
                match = &tail;
            }
            if (!match || !match->original_links || !match->original_links() ||
                match->rows.packed_stride != recipe.bank.vertex_stride ||
                match->rows.source_stride != recipe.entry.source_row_stride) continue;
            try {
                auto kernel = std::make_shared<D3D12GeometryCompute>();
                if (SUCCEEDED(InitializeD3D12IndexedPacker(*kernel, device, match->rows)))
                    entries_[n] = {&recipe, match, std::move(kernel)};
            } catch (const std::bad_alloc&) {
                // Optional preparation failed. The caller retains the ordinary route.
            }
        }
    }

    // Plan for a full, promoted geometry packet. Source ownership, exact
    // indices, carryover and column headers are still the caller's proofs.
    template<class Layout>
    bool Plan(const Recipe& recipe, const Layout& layout, const IndexedPackerGpuInput& input,
              size_t limit, OrderedGeometryDispatch& dispatch) const noexcept {
        const auto entry = std::find_if(entries_.begin(), entries_.end(),
            [&](const Entry& candidate) { return candidate.recipe == &recipe; });
        if (entry == entries_.end()) return false;
        const auto& shape = layout.Shape();
        const auto& rows = entry->tail->rows;
        if (input.encoding) {
            const auto& captured = *input.encoding;
            if (captured.source_stride != rows.source_stride || captured.packed_stride != rows.packed_stride ||
                captured.color_source != rows.color_source || captured.color_destination != rows.color_destination ||
                !std::ranges::equal(captured.copied, rows.copied)) return false;
        }
        const uint64_t vertices = uint64_t(input.leading) + uint64_t(input.columns) * input.rows;
        if (vertices != shape.vertex_count || vertices > recipe.bank.vertex_capacity ||
            layout.Converted() || layout.IsIndexView() || !shape.index16 || shape.base_vertex ||
            shape.buffer_count != 1 || shape.buffers[0].stride != rows.packed_stride ||
            shape.buffers[0].bytes != vertices * rows.packed_stride)
            return false;
        const auto plan = PlanIndexedPackerGpu(rows, input.columns, input.rows, input.leading,
            shape.index_count, input.rounding, layout.BufferOffset(0), layout.IndexOffset(),
            layout.Bytes(), limit);
        if (!plan) return false;
        dispatch = {entry->kernel, plan->input_bytes, plan->constants, plan->groups};
        return true;
    }

private:
    std::array<Entry, Count> entries_{};
};

} // namespace temp_recomp
