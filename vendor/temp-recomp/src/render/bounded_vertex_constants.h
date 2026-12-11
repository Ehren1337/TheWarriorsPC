#pragma once

#include "xbox_vertex_constants.h"

#include <array>
#include <bit>
#include <optional>

namespace gpu {

// The original shader still clamps relative addresses to the Xbox bank.
// The proof lets their consecutive tail move together into the dense bank.
class BoundedVertexConstants {
    struct Factor {
        uint16_t component = 0;
        uint8_t input = 0;
        bool valid = false;
        bool operator==(const Factor&) const = default;
    };
    static constexpr size_t max_factors = 8;
    const VertexInstructionReader* source_;
    VertexConstantLayout layout_;
    std::array<Factor, max_factors> factors_;
    uint16_t required_inputs_;
    uint8_t count_;
    uint8_t tail_;

    BoundedVertexConstants(const VertexInstructionReader& source, VertexConstantReads dense,
                           const std::array<Factor, max_factors>& factors, unsigned count, unsigned tail)
        : source_(&source), layout_(dense), factors_(factors), required_inputs_(0),
          count_(uint8_t(count)), tail_(uint8_t(tail)) {
        for (unsigned i = 0; i < count_; ++i) required_inputs_ |= uint16_t(1u << factors_[i].input);
    }

    static Factor Product(const VertexInstruction& i, unsigned lane) noexcept {
        if (i.vector != VertexVectorOp::Multiply) return {};
        const auto& input = i.a.kind == VertexOperandKind::Input ? i.a : i.b;
        const auto& uniform = i.a.kind == VertexOperandKind::Input ? i.b : i.a;
        if (input.kind != VertexOperandKind::Input || input.index >= 16 || input.negate ||
            uniform.kind != VertexOperandKind::Constant || uniform.index >= 192 ||
            uniform.negate || uniform.relative || uniform.lanes[lane] >= 4)
            return {};
        return {uint16_t(uniform.index * 4 + uniform.lanes[lane]), input.index, true};
    }

public:
    // This plan must stay with the immutable instruction reader that produced
    // it. A fixed operation after a relative read still participates in packing.
    static std::optional<BoundedVertexConstants> Inspect(const VertexInstructionReader& program) {
        VertexConstantReads reads;
        if (!VertexConstantUsage(program, reads) || !reads.relative) return {};
        std::array<std::array<Factor, 4>, 12> temporary{};
        std::array<Factor, max_factors> used_factors{};
        Factor address{};
        bool wrote_address = false;
        unsigned count = 0;
        unsigned tail = 192;
        for (size_t n = 0; n < program.Size(); ++n) {
            const auto i = program.Read(n);
            const auto used = UsedVertexOperands(i);
            const auto inspect = [&](bool active, const VertexOperand& op) {
                if (!active || op.kind != VertexOperandKind::Constant || !op.relative) return true;
                if (wrote_address) {
                    if (!address.valid) return false;
                    const auto end = used_factors.begin() + count;
                    if (std::find(used_factors.begin(), end, address) == end) {
                        if (count == used_factors.size()) return false;
                        used_factors[count++] = address;
                    }
                }
                tail = std::min(tail, unsigned(op.index));
                return true;
            };
            if (!inspect(used.a, i.a) || !inspect(used.b, i.b) || !inspect(used.c, i.c)) return {};

            // Both operations read before writing. A following scalar write
            // to the same temporary invalidates the vector result at that lane.
            if (i.vector == VertexVectorOp::AddressFloor) {
                wrote_address = true;
                address = i.a.kind == VertexOperandKind::Temporary && !i.a.negate &&
                    i.a.index < temporary.size() && i.a.lanes[0] < 4
                    ? temporary[i.a.index][i.a.lanes[0]] : Factor{};
            } else if (i.vector_write.temporary < temporary.size()) {
                for (unsigned lane = 0; lane < 4; ++lane)
                    if (i.vector_write.mask & (1u << lane))
                        temporary[i.vector_write.temporary][lane] = Product(i, lane);
            }
            if (i.scalar_write.temporary < temporary.size()) {
                for (unsigned lane = 0; lane < 4; ++lane)
                    if (i.scalar_write.mask & (1u << lane))
                        temporary[i.scalar_write.temporary][lane] = {};
            }
            if (i.end) break;
        }
        if (!count || tail >= 192) return {};
        reads.relative = false;
        for (unsigned reg = tail; reg < 192; ++reg)
            reads.fixed[reg / 64] |= uint64_t{1} << (reg % 64);
        // A layout must save at least one aligned constant-buffer allocation unit.
        if (reads.FixedCount() > 176) return {};
        return BoundedVertexConstants(program, reads, used_factors, count, tail);
    }

    bool Matches(const VertexInstructionReader& program) const noexcept { return source_ == &program; }
    const VertexConstantLayout& Layout() const noexcept { return layout_; }
    unsigned Tail() const noexcept { return tail_; }
    uint16_t RequiredInputs() const noexcept { return required_inputs_; }

    // The caller certifies that each listed assembled input lane is finite in
    // [0,1]. Positive finite uniform factors keep floor(x + 0.001) and the old
    // base-register addition nonnegative and well within signed integer range.
    bool Accepts(uint16_t normalized_inputs, std::span<const std::array<float, 4>, 192> bank) const noexcept {
        if (required_inputs_ & ~normalized_inputs) return false;
        constexpr uint32_t limit = std::bit_cast<uint32_t>(65536.0f);
        for (unsigned i = 0; i < count_; ++i) {
            const auto component = factors_[i].component;
            const auto bits = std::bit_cast<uint32_t>(bank[component / 4][component % 4]);
            if (bits > limit && bits != UINT32_C(0x80000000)) return false;
        }
        return true;
    }
};

std::string BoundedVertexProgramHlsl(const VertexInstructionReader&, const BoundedVertexConstants&,
                                     uint16_t regs, uint64_t decode, bool canonical);

} // namespace gpu
