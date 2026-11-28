#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <tuple>
#include <type_traits>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>

namespace temp_recomp {
// Missing option enables the verified native path. Explicit unknown values
// conservatively select full uploads; env0 retains the reference path.
inline bool UseCompactConstantUploads(const char* value) {
    return !value || std::strcmp(value, "1") == 0;
}

struct ConstantReadPrefix {
    uint32_t bytes = 0;
    bool known = false;
    bool reads_selected_range = true;  // Also true when range use is unknown.
};

inline bool HasDxbcReflection(const void* code, size_t size) {
    if (!code || size < 32) return false;
    const auto* bytes = static_cast<const uint8_t*>(code);
    if (std::memcmp(bytes, "DXBC", 4)) return false;
    const auto word = [bytes](size_t offset) {
        uint32_t value; std::memcpy(&value, bytes + offset, 4); return value;
    };
    if (word(24) != size) return false;
    const uint32_t count = word(28);
    if (count > (size - 32) / 4) return false;
    bool found = false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t offset = word(32 + size_t(i) * 4);
        if (offset < 32 + size_t(count) * 4 || offset > size - 8) return false;
        const uint32_t length = word(size_t(offset) + 4);
        if (length > size - size_t(offset) - 8) return false;
        if (!std::memcmp(bytes + offset, "RDEF", 4)) {
            if (found || length < 28) return false;
            found = true;
        }
    }
    return found; // D3DReflect alone may return an empty object for stripped code.
}

// Reuse one validated DXBC reflection across analyses of the same shader.
class DxbcReflection {
public:
    DxbcReflection(const void* code, size_t size) {
        if (!HasDxbcReflection(code, size)) return;
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
        if (FAILED(D3DReflect(code, size, IID_PPV_ARGS(&reflection)))) return;
        D3D11_SHADER_DESC description{};
        if (FAILED(reflection->GetDesc(&description))) return;
        bindings_ = description.BoundResources;
        reflection_.Attach(reflection.Detach());
    }

    explicit operator bool() const noexcept { return reflection_ != nullptr; }
    uint32_t BindingCount() const noexcept { return bindings_; }
    ID3D11ShaderReflection* operator->() const noexcept { return reflection_.Get(); }

private:
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection_;
    uint32_t bindings_ = 0;
};

// Strip restart preserves input-assembler topology and per-vertex values.
// Reflected interfaces using draw-local identifiers require the original draws.
inline bool ShaderHasStableStripInputs(const void* code, size_t size) {
    const DxbcReflection reflection(code, size);
    D3D11_SHADER_DESC description{};
    if (!reflection || FAILED(reflection->GetDesc(&description)) || !description.InputParameters)
        return false;
    for (uint32_t n = 0; n < description.InputParameters; ++n) {
        D3D11_SIGNATURE_PARAMETER_DESC input{};
        if (FAILED(reflection->GetInputParameterDesc(n, &input)) || !input.SemanticName)
            return false;
        if (input.SystemValueType == D3D_NAME_VERTEX_ID ||
            input.SystemValueType == D3D_NAME_PRIMITIVE_ID ||
            input.SystemValueType == D3D_NAME_INSTANCE_ID ||
            !_stricmp(input.SemanticName, "SV_VertexID") ||
            !_stricmp(input.SemanticName, "SV_PrimitiveID") ||
            !_stricmp(input.SemanticName, "SV_InstanceID"))
            return false;
    }
    return true;
}

// Reflect compiled code, including shader extensions. A used array/structure is
// conservatively kept in full; this does not infer individual index ranges.
inline ConstantReadPrefix ReflectConstantReadPrefix(const DxbcReflection& reflection,
                                                    uint32_t slot, uint32_t full,
                                                    uint32_t first = 0, uint32_t bytes = 0) {
    const ConstantReadPrefix fallback{full, false};
    if (!full || first > full || bytes > full - first || !reflection) return fallback;
    uint32_t end = 0;
    bool selected = false;
    bool found = false;
    for (uint32_t i = 0; i < reflection.BindingCount(); ++i) {
        D3D11_SHADER_INPUT_BIND_DESC binding{};
        if (FAILED(reflection->GetResourceBindingDesc(i, &binding))) return fallback;
        if (binding.Type != D3D_SIT_CBUFFER || binding.BindPoint != slot) continue;
        if (found || binding.BindCount != 1 || !binding.Name) return fallback;
        found = true;
        auto* buffer = reflection->GetConstantBufferByName(binding.Name);
        if (!buffer) return fallback;
        D3D11_SHADER_BUFFER_DESC desc{};
        if (FAILED(buffer->GetDesc(&desc)) || desc.Type != D3D_CT_CBUFFER || desc.Size != full)
            return fallback;
        for (uint32_t j = 0; j < desc.Variables; ++j) {
            auto* variable = buffer->GetVariableByIndex(j);
            D3D11_SHADER_VARIABLE_DESC value{};
            if (!variable || FAILED(variable->GetDesc(&value))) return fallback;
            if (value.StartOffset > full || value.Size > full - value.StartOffset) return fallback;
            if (value.uFlags & D3D_SVF_USED) {
                const auto last = value.StartOffset + value.Size;
                end = (std::max)(end, last);
                selected |= bytes && value.Size && first < last && value.StartOffset < first + bytes;
            }
        }
    }
    return {end, true, !bytes || selected}; // A reflected shader with no binding does not read it.
}

inline ConstantReadPrefix ReflectConstantReadPrefix(const void* code, size_t size,
                                                    uint32_t slot, uint32_t full,
                                                    uint32_t first = 0, uint32_t bytes = 0) {
    if (!full || first > full || bytes > full - first) return {full, false};
    return ReflectConstantReadPrefix(DxbcReflection(code, size), slot, full, first, bytes);
}

inline uint32_t ConstantUploadPrefix(ConstantReadPrefix vertex, ConstantReadPrefix pixel,
                                     uint32_t full) {
    if (!vertex.known || !pixel.known || vertex.bytes > full || pixel.bytes > full || full < 16)
        return full;
    // Keep a valid nonempty root-CBV allocation even when neither stage reads it.
    return (std::max)(16u, (std::max)(vertex.bytes, pixel.bytes));
}

/* The whole scratch object is available to captures, extensions and additional
 * stages. Ordinary draws transfer only the compact prefix already proven by
 * reflection. Initialize that prefix before any producer writes to it. */
template<class Constants>
inline uint32_t PrepareDrawConstantScratch(Constants& scratch,
    ConstantReadPrefix vertex, ConstantReadPrefix pixel, bool compact, bool full_snapshot) noexcept {
    static_assert(std::is_trivially_copyable_v<Constants>);
    constexpr uint32_t full = sizeof(Constants);
    const uint32_t upload = compact ? ConstantUploadPrefix(vertex, pixel, full) : full;
    std::memset(&scratch, 0, full_snapshot ? full : upload);
    return upload;
}


// Match the renderer's four texture stages. An intersecting read keeps the
// entire field, including values in dynamically indexed arrays.
template<class Fragment, class Constants>
inline void FillBumpConstants(const Fragment& fragment, Constants& constants,
                              uint32_t observable_bytes) noexcept {
    static_assert(std::is_standard_layout_v<Constants>);
    static_assert(sizeof(constants.bump) == sizeof(fragment.bump));
    static_assert(std::extent_v<decltype(constants.bumpl)> == std::tuple_size_v<decltype(fragment.bump_luma)>);
    static_assert(sizeof(constants.bumpl[0]) >= sizeof(fragment.bump_luma[0]));
    if (observable_bytes > offsetof(Constants, bump))
        std::memcpy(constants.bump, fragment.bump.data(), sizeof(constants.bump));
    if (observable_bytes > offsetof(Constants, bumpl))
        for (size_t i = 0; i < fragment.bump_luma.size(); ++i)
            std::memcpy(constants.bumpl[i], fragment.bump_luma[i].data(), sizeof(fragment.bump_luma[i]));
}

} // namespace temp_recomp
