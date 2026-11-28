// Disk hits precede speculative waits. Only consumed warning-free compilation
// enters the existing disk cache.
#pragma once

#include "shader_prepare_queue.h"
#include "d3d_shader_cache.h"

#include <cstring>
#include <wrl/client.h>

namespace temp_recomp {

struct D3DShaderPrepareResult {
    Microsoft::WRL::ComPtr<ID3DBlob> code;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    HRESULT status = E_FAIL;
    bool valid = false;
    bool compiled = false;

    size_t Bytes() const noexcept {
        return (code ? code->GetBufferSize() : 0) + (errors ? errors->GetBufferSize() : 0);
    }
};

using D3DShaderPrepareQueue = BasicShaderPrepareQueue<D3DShaderPrepareResult>;
using ShaderPrepareTake = bool(*)(D3DShaderPrepareQueue*, const std::string&, const char*, const char*,
                                 D3DShaderPrepareResult&);
using ShaderCachedCompile = decltype(&temp_d3d_shader_compile_cached);

inline D3DShaderPrepareResult CompileDeferredD3DShader(const std::string& source, const std::string& entry,
                                                       const std::string& profile) {
    D3DShaderPrepareResult result;
    int compiled = 0;
    result.status = temp_d3d_shader_compile_deferred(source.data(), source.size(), nullptr,
        entry.c_str(), profile.c_str(), D3DCOMPILE_OPTIMIZATION_LEVEL1, 0,
        result.code.GetAddressOf(), result.errors.GetAddressOf(), &compiled);
    result.valid = FAILED(result.status) || result.code;
    result.compiled = compiled != 0;
    return result;
}

inline HRESULT PrepareD3DShader(D3DShaderPrepareQueue* queue, const std::string& source,
    const char* entry, const char* profile, ID3DBlob** code, ID3DBlob** errors, int* compiled,
    ShaderPrepareTake take = nullptr, bool exact_ready_first = false,
    ShaderCachedCompile compile = temp_d3d_shader_compile_cached,
    decltype(&temp_d3d_shader_cache_publish) publish = temp_d3d_shader_cache_publish) {
    if (code) *code = nullptr;
    if (errors) *errors = nullptr;
    if (compiled) *compiled = 0;
    const auto compile_now = [&] {
        return compile(source.data(), source.size(), nullptr, entry, profile,
                       D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, code, errors, compiled);
    };

    D3DShaderPrepareResult result;
    const bool ready = queue && exact_ready_first && queue->Take(source, entry, profile, result, true);
    if (!ready && queue && temp_d3d_shader_cache_lookup(source.data(), source.size(), nullptr,
            entry, profile, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, code) == S_OK) {
        if (exact_ready_first) queue->DiscardUnstarted(source, entry, profile);
        return S_OK;
    }

    HRESULT demand_status;
    if (!ready && queue && exact_ready_first &&
        queue->CompileQueuedForDemand(source, entry, profile, [&] { demand_status = compile_now(); }))
        return demand_status;

    if (!ready && !(queue && (take ? take(queue, source, entry, profile, result)
                                  : queue->Take(source, entry, profile, result))))
        return compile_now();

    const size_t code_bytes = result.code ? result.code->GetBufferSize() : 0;
    if (SUCCEEDED(result.status)) {
        if (code_bytes < 32) return compile_now();
        const auto* data = static_cast<const uint8_t*>(result.code->GetBufferPointer());
        uint32_t bytes = 0;
        std::memcpy(&bytes, data + 24, sizeof(bytes));
        if (std::memcmp(data, "DXBC", 4) || bytes != code_bytes) return compile_now();
    }

    if (compiled) *compiled = result.compiled;
    if (code_bytes) {
        if (!code) return E_POINTER;
        *code = result.code.Detach();
    }
    const bool has_diagnostics = result.errors != nullptr;
    if (errors && has_diagnostics && result.errors->GetBufferSize())
        *errors = result.errors.Detach();
    if (result.status == S_OK && result.compiled && code && *code && !has_diagnostics)
        publish(source.data(), source.size(), nullptr, entry, profile,
                D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, *code, 0);
    return result.status;
}

} // namespace temp_recomp
