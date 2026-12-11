// Texture-coordinate generation and texture-matrix enables as the older
// library last flushed them into the command stream.
#pragma once
#include "../../render/native_graphics_state.h"
#include <array>
#include <bit>
#include <cstdint>
#include <optional>

namespace xdk {
// The older library applies D3DTSS_TEXCOORDINDEX and
// D3DTSS_TEXTURETRANSFORMFLAGS lazily. A primitive it pushes before its next
// flush is drawn with the generation and matrix the hardware last received,
// even after the title has changed the CPU table. The commands are the truth:
// NV097_SET_TEXGEN_S(stage) gives the generation and
// NV097_SET_TEXTURE_MATRIX_ENABLE(stage) whether the transform applies. Only
// the native snapshot changes, so the vertex and pixel sides agree; the
// title's CPU table and its getters keep the title's values. The coordinate
// set stays the table's: the library routes it through the vertex format.
class InlineTextureCoordinateState {
    struct Stage {
        std::optional<uint32_t> generation;  // D3DTSS_TCI_* generation, high word
        std::optional<bool> transform;
        std::array<uint32_t, 8> rows{};      // the matrix's R and Q rows as sent
    };
    std::array<Stage, 4> stages_{};

    static std::optional<uint32_t> Generation(uint32_t mode) {
        switch (mode) {
        case 0x0000: return 0;  // DISABLE: the vertex's own coordinates
        case 0x8511: return 1;  // NORMAL_MAP: D3DTSS_TCI_CAMERASPACENORMAL
        case 0x2400: return 2;  // EYE_LINEAR: D3DTSS_TCI_CAMERASPACEPOSITION
        case 0x8512: return 3;  // REFLECTION_MAP: D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR
        default: return std::nullopt;  // no table equivalent: keep the table's choice
        }
    }

    // The library writes the transform flags into the matrix it sends: Q is
    // (0,0,0,1) unless projected, and a projected three-element result moves
    // its third element to Q and clears R.
    static uint32_t Flags(const std::array<uint32_t, 8>& rows) {
        const auto zero = [&](unsigned first) {
            for (unsigned i = first; i < first + 4; ++i)
                if (std::bit_cast<float>(rows[i]) != 0.0f) return false;
            return true;
        };
        const bool r_zero = zero(0);
        const bool q_unit = std::bit_cast<float>(rows[4]) == 0.0f && std::bit_cast<float>(rows[5]) == 0.0f &&
                            std::bit_cast<float>(rows[6]) == 0.0f && std::bit_cast<float>(rows[7]) == 1.0f;
        if (q_unit) return r_zero ? 2u : 3u;
        return r_zero ? 0x103u : 0x104u;
    }

public:
    void Reset() { *this = InlineTextureCoordinateState{}; }

    // S selects the stage's generation; T, R and Q carry the same request.
    static bool Method(uint32_t method) {
        return (method >= 0x3c0 && method < 0x400) || (method >= 0x420 && method < 0x430) ||
               (method >= 0x6c0 && method < 0x7c0);
    }

    void Write(uint32_t method, uint32_t value) {
        if (method >= 0x3c0 && method < 0x400) {
            if ((method & 0xc) == 0) stages_[(method - 0x3c0) / 16].generation = Generation(value);
        } else if (method >= 0x420 && method < 0x430) {
            stages_[(method - 0x420) / 4].transform = value != 0;
        } else if (method >= 0x6c0 && method < 0x7c0) {
            const unsigned word = (method - 0x6c0) / 4;
            if (word % 16 >= 8) stages_[word / 16].rows[word % 16 - 8] = value;
        }
    }

    // After the table refresh: the stages' words as the hardware has them.
    // A table whose flags agree with an enabled matrix keeps its exact flags.
    // True when a transform flag changed, which the pixel expressions read.
    bool ApplyTo(gpu::State& state) const {
        bool flags_changed = false;
        for (unsigned t = 0; t < 4; ++t) {
            const auto& stage = stages_[t];
            auto& tci = state.tss[t][gpu::kTssTexCoordIndex];
            auto& ttf = state.tss[t][gpu::kTssTextureTransformFlags];
            if (stage.generation) {
                const uint32_t value = (tci & 0xffffu) | (*stage.generation << 16);
                if (value != tci) {
                    tci = value;
                    state.Mark(&tci, sizeof(tci));
                }
            }
            if (stage.transform) {
                const uint32_t value = !*stage.transform ? 0 : (ttf & 7) ? ttf : Flags(stage.rows);
                if (value != ttf) {
                    ttf = value;
                    state.Mark(&ttf, sizeof(ttf));
                    flags_changed = true;
                }
            }
        }
        return flags_changed;
    }
};
} // namespace xdk
