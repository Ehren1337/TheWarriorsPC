#pragma once

#include "xbox_vertex_instructions.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>

namespace gpu {

struct FeedbackVertexProjection {
    unsigned input;
    unsigned bias;
    std::array<unsigned, 4> dot;
    unsigned scale, shift;
    bool operator==(const FeedbackVertexProjection&) const = default;
};

namespace feedback_vertex_detail {

using Lanes = std::array<uint8_t, 4>;
constexpr Lanes kIdentity{0, 1, 2, 3};
constexpr Lanes kWwww{3, 3, 3, 3};
constexpr unsigned kPosition = 12;

struct Writer {
    size_t instruction;
    bool scalar;
    bool operator==(const Writer&) const = default;
};

inline std::optional<Writer> Find(std::span<const VertexInstruction> ir, size_t before,
                           unsigned reg, unsigned lane) {
    const unsigned bit = 1u << lane;
    for (size_t i = before; i-- > 0;) {
        const auto& op = ir[i];
        if (op.vector == VertexVectorOp::None && op.scalar == VertexScalarOp::None) continue;
        if (reg == kPosition && op.output == VertexOutput::Position && (op.output_mask & bit))
            return Writer{i, op.output_scalar};
        if (op.scalar_write.temporary == reg && (op.scalar_write.mask & bit))
            return Writer{i, true};
        if (op.vector != VertexVectorOp::AddressFloor &&
            op.vector_write.temporary == reg && (op.vector_write.mask & bit))
            return Writer{i, false};
    }
    return {};
}

inline std::optional<Writer> UniformWriter(std::span<const VertexInstruction> ir, size_t before,
                                    unsigned reg, unsigned lanes) {
    const auto matching = Find(ir, before, reg, 0);
    if (!matching) return {};
    for (unsigned lane = 1; lane < lanes; ++lane)
        if (Find(ir, before, reg, lane) != matching) return {};
    return matching;
}

inline bool Is(const VertexOperand& operand, VertexOperandKind kind, Lanes lanes) {
    return operand.kind == kind && operand.lanes == lanes && !operand.negate && !operand.relative;
}
inline bool Const(const VertexOperand& operand) {
    return Is(operand, VertexOperandKind::Constant, kIdentity) && operand.index < 192;
}
inline bool Temp(const VertexOperand& operand, Lanes lanes) {
    return Is(operand, VertexOperandKind::Temporary, lanes) && operand.index < kPosition;
}

}  // namespace feedback_vertex_detail

// Trace the last writers seen by position and its inputs. Color, fog and UV
// arithmetic never qualify a shader by register number, cache key or address.
inline std::optional<FeedbackVertexProjection> RecognizeFeedbackVertexProjection(const VertexInstructionReader& program) {
    using namespace feedback_vertex_detail;
    constexpr size_t kMaximumInstructions = 256;
    const auto available = program.Size();
    if (!available || available > kMaximumInstructions) return {};
    std::array<VertexInstruction, kMaximumInstructions> decoded;
    size_t count = 0;
    do {
        decoded[count] = program.Read(count);
        if (decoded[count++].end) break;
    } while (count < available);
    const std::span ir(decoded.data(), count);

    const auto combine = UniformWriter(ir, count, kPosition, 3);
    const auto final_w = Find(ir, count, kPosition, 3);
    if (!combine || combine->scalar || !final_w || final_w->scalar) return {};
    const auto& mad = ir[combine->instruction];
    if (mad.vector != VertexVectorOp::MultiplyAdd ||
        !Is(mad.a, VertexOperandKind::Position, kIdentity) ||
        !Temp(mad.b, {0, 0, 0, 0}) || !Const(mad.c)) return {};

    const auto scale_result = UniformWriter(ir, combine->instruction, kPosition, 3);
    const auto reciprocal = Find(ir, combine->instruction, mad.b.index, 0);
    if (!scale_result || scale_result->scalar || !reciprocal || !reciprocal->scalar) return {};
    const auto& multiply = ir[scale_result->instruction];
    const auto& rcc = ir[reciprocal->instruction];
    if (multiply.vector != VertexVectorOp::Multiply ||
        !Is(multiply.a, VertexOperandKind::Position, kIdentity) || !Const(multiply.b) ||
        rcc.scalar != VertexScalarOp::ReciprocalClamped ||
        !Is(rcc.c, VertexOperandKind::Position, kWwww) ||
        Find(ir, reciprocal->instruction, kPosition, 3) != final_w ||
        Find(ir, scale_result->instruction, kPosition, 3) != final_w) return {};

    FeedbackVertexProjection recipe{0, 0, {}, multiply.b.index, mad.c.index};
    std::optional<Writer> vertex_source;
    for (unsigned lane = 0; lane < 4; ++lane) {
        const auto dot = Find(ir, scale_result->instruction, kPosition, lane);
        if (!dot || dot->scalar) return {};
        const auto& expression = ir[dot->instruction];
        if (expression.vector != VertexVectorOp::Dot4 ||
            !Temp(expression.a, kIdentity) || !Const(expression.b)) return {};
        const auto input = UniformWriter(ir, dot->instruction, expression.a.index, 4);
        if (!input || input->scalar || (vertex_source && vertex_source != input)) return {};
        vertex_source = input;
        recipe.dot[lane] = expression.b.index;
    }

    const auto& add = ir[vertex_source->instruction];
    if (add.vector != VertexVectorOp::Add ||
        !Is(add.a, VertexOperandKind::Input, kIdentity) || add.a.index >= 16 || !Const(add.c)) return {};
    recipe.input = add.a.index;
    recipe.bias = add.c.index;
    return recipe;
}

}  // namespace gpu

