#include "dxc_shader_compiler.h"

#include <d3d12shader.h>
#include <dxcapi.h>
#include <new>
#include <utility>

namespace temp_recomp {
namespace {

using Microsoft::WRL::ComPtr;

// Declare this before the DXC interfaces so they release before the module.
struct CompilerLibrary {
    HMODULE handle = nullptr;
    ~CompilerLibrary() { if (handle) FreeLibrary(handle); }
};

bool IsDrawLocalInput(const D3D12_SIGNATURE_PARAMETER_DESC& input) {
    return input.SystemValueType == D3D_NAME_VERTEX_ID ||
           input.SystemValueType == D3D_NAME_PRIMITIVE_ID ||
           input.SystemValueType == D3D_NAME_INSTANCE_ID ||
           !_stricmp(input.SemanticName, "SV_VertexID") ||
           !_stricmp(input.SemanticName, "SV_PrimitiveID") ||
           !_stricmp(input.SemanticName, "SV_InstanceID");
}

} // namespace

struct DxcShaderCompiler::State {
    CompilerLibrary library;
    ComPtr<IDxcCompiler3> compiler;
    ComPtr<IDxcUtils> utils;
};

DxcShaderCompiler::DxcShaderCompiler(std::unique_ptr<State> state) : state_(std::move(state)) {}
DxcShaderCompiler::~DxcShaderCompiler() = default;

HRESULT DxcShaderCompiler::Open(const std::filesystem::path& library,
                                std::unique_ptr<DxcShaderCompiler>& session) try {
    if (!library.is_absolute()) return E_INVALIDARG;
    auto state = std::make_unique<State>();
    state->library.handle = LoadLibraryExW(library.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!state->library.handle) return HRESULT_FROM_WIN32(GetLastError());

    const auto create = reinterpret_cast<DxcCreateInstanceProc>(
        GetProcAddress(state->library.handle, "DxcCreateInstance"));
    if (!create) return HRESULT_FROM_WIN32(GetLastError());

    HRESULT status = create(CLSID_DxcCompiler, IID_PPV_ARGS(&state->compiler));
    if (FAILED(status)) return status;
    status = create(CLSID_DxcUtils, IID_PPV_ARGS(&state->utils));
    if (FAILED(status)) return status;
    session.reset(new DxcShaderCompiler(std::move(state)));
    return S_OK;
} catch (const std::bad_alloc&) {
    return E_OUTOFMEMORY;
}

HRESULT DxcShaderCompiler::CaptureMetadata(State& state, const void* bytes, size_t size,
                                           DxcShaderMetadata& output) {
    const DxcBuffer input{bytes, size, 0};
    ComPtr<ID3D12ShaderReflection> reflection;
    HRESULT status = state.utils->CreateReflection(&input, IID_PPV_ARGS(&reflection));
    if (FAILED(status)) return status;
    D3D12_SHADER_DESC shader{};
    status = reflection->GetDesc(&shader);
    if (FAILED(status)) return status;

    output.resources_.reserve(shader.BoundResources);
    for (uint32_t index = 0; index < shader.BoundResources; ++index) {
        D3D12_SHADER_INPUT_BIND_DESC binding{};
        status = reflection->GetResourceBindingDesc(index, &binding);
        if (FAILED(status)) return status;
        if (!binding.BindCount) return E_FAIL;

        DxcShaderMetadata::Resource resource{binding.Type, binding.BindPoint,
                                             binding.BindCount, binding.Space};
        if (binding.Type == D3D_SIT_CBUFFER && binding.BindCount == 1) {
            if (!binding.Name) return E_FAIL;
            auto* buffer = reflection->GetConstantBufferByName(binding.Name);
            D3D12_SHADER_BUFFER_DESC layout{};
            if (!buffer) return E_FAIL;
            status = buffer->GetDesc(&layout);
            if (FAILED(status)) return status;
            if (layout.Type != D3D_CT_CBUFFER) return E_FAIL;
            resource.buffer_bytes = layout.Size;
            for (uint32_t field = 0; field < layout.Variables; ++field) {
                auto* variable = buffer->GetVariableByIndex(field);
                D3D12_SHADER_VARIABLE_DESC value{};
                if (!variable) return E_FAIL;
                status = variable->GetDesc(&value);
                if (FAILED(status)) return status;
                if (value.StartOffset > layout.Size || value.Size > layout.Size - value.StartOffset)
                    return E_FAIL;
                if (value.uFlags & D3D_SVF_USED)
                    resource.used_fields.push_back({value.StartOffset, value.Size});
            }
        }
        output.resources_.push_back(std::move(resource));
    }

    output.stable_strip_inputs_ = shader.InputParameters != 0;
    for (uint32_t index = 0; index < shader.InputParameters; ++index) {
        D3D12_SIGNATURE_PARAMETER_DESC parameter{};
        status = reflection->GetInputParameterDesc(index, &parameter);
        if (FAILED(status)) return status;
        if (!parameter.SemanticName) return E_FAIL;
        if (IsDrawLocalInput(parameter)) output.stable_strip_inputs_ = false;
    }
    output.available_ = true;
    return S_OK;
}

HRESULT DxcShaderCompiler::Compile(std::string_view source, std::wstring_view entry,
                                   std::wstring_view profile, DxcShaderResult& result,
                                   DxcShaderArithmetic arithmetic) const try {
    result = {};
    const auto invalid_argument = [](std::wstring_view value) {
        return value.empty() || value.find(L'\0') != value.npos || value.starts_with(L'-') ||
               value.starts_with(L'/');
    };
    if (source.empty() || invalid_argument(entry) || invalid_argument(profile)) return E_INVALIDARG;

    const std::wstring entry_name(entry), target(profile);
    LPCWSTR arguments[] = {L"temp-recomp.hlsl", L"-T", target.c_str(), L"-E", entry_name.c_str(),
                            L"-HV", L"2016", L"-Ges", L"-O3", L"-Qstrip_reflect", L"-Fre", L"temp-recomp.reflection", L"-Gis"};
    UINT32 argument_count = static_cast<UINT32>(std::size(arguments));
    if (arithmetic == DxcShaderArithmetic::CompilerDefault) --argument_count;
    const DxcBuffer input{source.data(), source.size(), DXC_CP_UTF8};
    ComPtr<IDxcResult> compiled;
    HRESULT status = state_->compiler->Compile(&input, arguments,
        argument_count, nullptr, IID_PPV_ARGS(&compiled));
    if (FAILED(status)) return status;

    ComPtr<IDxcBlobUtf8> diagnostics;
    if (SUCCEEDED(compiled->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&diagnostics), nullptr)) &&
        diagnostics && diagnostics->GetStringLength())
        result.diagnostics.assign(diagnostics->GetStringPointer(), diagnostics->GetStringLength());

    HRESULT compile_status = E_FAIL;
    status = compiled->GetStatus(&compile_status);
    if (FAILED(status)) return status;
    if (FAILED(compile_status)) return compile_status;

    ComPtr<IDxcBlob> object;
    status = compiled->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
    if (FAILED(status)) return status;
    if (!object || !object->GetBufferSize() || !object->GetBufferPointer()) return E_FAIL;

    DxcShaderMetadata metadata;
    const auto* bytes = static_cast<const uint8_t*>(object->GetBufferPointer());
    const size_t size = object->GetBufferSize();
    ComPtr<IDxcBlob> reflection;
    status = compiled->GetOutput(DXC_OUT_REFLECTION, IID_PPV_ARGS(&reflection), nullptr);
    if (FAILED(status)) return status;
    if (!reflection || !reflection->GetBufferPointer() || !reflection->GetBufferSize()) return E_FAIL;
    status = CaptureMetadata(*state_, reflection->GetBufferPointer(), reflection->GetBufferSize(), metadata);
    if (FAILED(status)) return status;
    result.bytecode.assign(bytes, bytes + size);
    result.metadata = std::move(metadata);
    return S_OK;
} catch (const std::bad_alloc&) {
    return E_OUTOFMEMORY;
}

bool DxcShaderMetadata::UsesTextureTables(bool vertex_stage) const noexcept {
    if (!available_) return true;
    for (const auto& resource : resources_) {
        if (resource.space || resource.count != 1) return true;
        if (resource.type == D3D_SIT_CBUFFER) continue;
        if (vertex_stage && resource.type == D3D_SIT_BYTEADDRESS && resource.slot == 4) continue;
        return true;
    }
    return false;
}

ConstantReadPrefix DxcShaderMetadata::ConstantReads(uint32_t slot, uint32_t full, uint32_t first,
                                                    uint32_t bytes) const noexcept {
    const ConstantReadPrefix fallback{full, false};
    if (!available_ || !full || first > full || bytes > full - first) return fallback;
    const Resource* buffer = nullptr;
    for (const auto& resource : resources_) {
        if (resource.type != D3D_SIT_CBUFFER || resource.slot != slot || resource.space) continue;
        if (buffer || resource.count != 1 || resource.buffer_bytes != full) return fallback;
        buffer = &resource;
    }

    uint32_t end = 0;
    bool selected = false;
    if (buffer) {
        for (const auto& field : buffer->used_fields) {
            const uint32_t last = field.offset + field.size;
            end = (std::max)(end, last);
            selected |= bytes && field.size && first < last && field.offset < first + bytes;
        }
    }
    return {end, true, !bytes || selected};
}

} // namespace temp_recomp
