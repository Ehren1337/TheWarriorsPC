#pragma once

#include "d3d_constant_reads.h"
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace temp_recomp {

class DxcShaderCompiler;

class DxcShaderMetadata {
public:
    bool UsesTextureTables(bool vertex_stage) const noexcept;
    bool HasStableStripInputs() const noexcept { return stable_strip_inputs_; }
    ConstantReadPrefix ConstantReads(uint32_t slot, uint32_t full, uint32_t first = 0,
                                    uint32_t bytes = 0) const noexcept;

private:
    friend class DxcShaderCompiler;
    struct Range {
        uint32_t offset;
        uint32_t size;
    };
    struct Resource {
        D3D_SHADER_INPUT_TYPE type;
        uint32_t slot;
        uint32_t count;
        uint32_t space;
        uint32_t buffer_bytes = 0;
        std::vector<Range> used_fields;
    };
    std::vector<Resource> resources_;
    bool available_ = false;
    bool stable_strip_inputs_ = false;
};

// Strict requests the compiler's IEEE-strict arithmetic mode. Some generated
// shaders explicitly express the required operations and use DXC defaults.
enum class DxcShaderArithmetic { Strict, CompilerDefault };

struct DxcShaderResult {
    std::vector<uint8_t> bytecode;
    DxcShaderMetadata metadata;
    std::string diagnostics;
};

// A session owns the loaded compiler and all of its interfaces. Callers can
// reuse it across a batch. Results own their bytes, diagnostics and metadata.
// Serialize calls within each session. Use separate sessions for concurrent jobs.
class DxcShaderCompiler {
public:
    // The application supplies the absolute path of its installed compiler.
    static HRESULT Open(const std::filesystem::path& library,
                        std::unique_ptr<DxcShaderCompiler>& session);
    ~DxcShaderCompiler();

    DxcShaderCompiler(const DxcShaderCompiler&) = delete;
    DxcShaderCompiler& operator=(const DxcShaderCompiler&) = delete;

    // The caller supplies generated, self-contained HLSL and explicit Shader
    // Model 6 profile and entry. Failed compilation returns diagnostics and no
    // usable shader.
    HRESULT Compile(std::string_view source, std::wstring_view entry,
                    std::wstring_view profile, DxcShaderResult& result,
                    DxcShaderArithmetic arithmetic = DxcShaderArithmetic::Strict) const;

private:
    struct State;
    explicit DxcShaderCompiler(std::unique_ptr<State> state);
    static HRESULT CaptureMetadata(State& state, const void* bytes, size_t size,
                                   DxcShaderMetadata& output);
    std::unique_ptr<State> state_;
};

} // namespace temp_recomp
