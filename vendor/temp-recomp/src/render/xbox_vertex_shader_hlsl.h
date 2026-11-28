#pragma once

#include "xbox_shader_hooks.h"
#include "xbox_vertex_instructions.h"

namespace gpu::shader_source {

// Shared by the independent vertex emitter and the existing fixed and pixel
// shader adapters. Keep their constant declarations and input decoding in sync.
std::string F(const char* format, ...);
const ShaderHooks& Hooks();
std::string Common(bool constant_eye = false);
void ValidateInstruction(const VertexInstruction& instruction);
std::string VsInputs(uint16_t regs, uint64_t decode);
extern const char* kVsHelpers;
extern const char* kVsPrologue;
extern const char* kVsEpilogue;

} // namespace gpu::shader_source
