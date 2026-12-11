// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <stdexcept>

namespace temp_recomp {

// DSP56300 Family Manual, chapters 3, 5 and 13. Signed intermediate values
// fit in a host int64_t before narrowing to the DSP's accumulator width.
struct AudioGpDataAlu {
    static constexpr uint64_t kWordMask = 0xffffff;
    static constexpr uint64_t kAccumulatorSign = uint64_t{1} << 55;
    static constexpr uint64_t kAccumulatorMask = 2 * kAccumulatorSign - 1;
    static constexpr int64_t kWordUnit = int64_t{1} << 24;
    static constexpr uint32_t kCarry = 1, kOverflow = 2, kZero = 4, kNegative = 8;
    static constexpr uint32_t kUnnormalized = 16, kExtension = 32, kLimit = 64, kScaling = 128;

    std::array<uint32_t, 4> inputs{}; // X0, Y0, X1, Y1
    std::array<int64_t, 2> accumulators{}; // A, B in sign-extended form
    uint32_t status = 0;

    static constexpr int64_t Signed(uint64_t bits, uint64_t sign) noexcept {
        return int64_t((bits & (2 * sign - 1)) ^ sign) - int64_t(sign);
    }

    static constexpr int64_t FromWord(uint32_t bits) noexcept {
        return Signed(bits, 0x800000) * kWordUnit;
    }

    uint32_t ReadAccumulator(unsigned index) {
        const auto scaling = ScaleShift();
        const uint64_t growth = uint64_t{1} << (45 + scaling);
        for (const int64_t value : accumulators)
            if ((uint64_t(value) ^ uint64_t(value >> 1)) & growth) status |= kScaling;
        const auto word = accumulators[index] >> (24 - scaling);
        constexpr int64_t limit = 0x800000;
        const auto limited = std::clamp(word, -limit, limit - 1);
        if (word != limited) status |= kLimit;
        return uint32_t(limited) & kWordMask;
    }

    void ExecuteImmediate(uint8_t operation, uint32_t value) {
        auto& destination = accumulators[(operation >> 3) & 1];
        const auto kind = operation & 7;
        if (kind == 1 || kind == 7) throw std::invalid_argument("Unsupported GP sum or comparison opcode");
        if (kind == 2 || kind == 3 || kind == 6) return Logical(kind, destination, value);
        AddSubCompare(kind, destination, FromWord(value), ScaleShift());
    }

    // MPYI, MPYRI, MACI and MACRI: operation bits as in a parallel multiply, the input register in bits 4-5.
    void MultiplyImmediate(uint8_t operation, uint32_t value) {
        const int scaling = ScaleShift();
        int64_t& destination = accumulators[(operation >> 3) & 1];
        destination = Product(destination, inputs[(operation >> 4) & 3], value, operation, scaling);
    }

    void CompareUnsigned(unsigned index, uint32_t operand) {
        constexpr uint64_t mask = (uint64_t{1} << 48) - 1;
        const uint64_t left = uint64_t(accumulators[index]) & mask;
        const uint64_t right = uint64_t(operand & kWordMask) << 24;
        SetCarry(left < right);
        Publish(int64_t(left) - int64_t(right), ScaleShift(), false, false);
    }

    void Shift(unsigned target, unsigned source, unsigned count, bool left) {
        const int64_t value = accumulators[source];
        const auto bits = uint64_t(value) & kAccumulatorMask;
        const auto scaling = ScaleShift();
        if (left) {
            SetCarry(count && count <= 56 && ((bits >> (56 - count)) & 1));
            const int64_t result = Signed(count < 56 ? bits << count : 0, kAccumulatorSign);
            const bool overflow = count < 56 ? (result >> count) != value : value != 0;
            accumulators[target] = Publish(result, scaling, false, false);
            if (overflow) status |= kOverflow | kLimit;
        } else {
            SetCarry(count && (uint64_t(value >> std::min(count - 1, 63u)) & 1));
            accumulators[target] = Publish(value >> std::min(count, 63u), scaling, false, false);
        }
    }

    void ExecuteParallel(uint8_t operation) {
        if (!operation) return; // Move-only instruction.
        const int scaling = ScaleShift();
        int64_t& destination = accumulators[(operation >> 3) & 1];

        if (operation & 0x80) {
            // Table 12-16 selects both multiplier inputs and the product sign.
            static constexpr uint8_t sources[8][2]{
                {0, 0}, {1, 1}, {2, 0}, {3, 1}, {0, 3}, {1, 0}, {2, 1}, {3, 2},
            };
            const auto& pair = sources[(operation >> 4) & 7];
            destination = Product(destination, inputs[pair[0]], inputs[pair[1]], operation, scaling);
            return;
        }

        if ((operation & 0xf7) == 0x13) {
            destination = Publish(0, scaling);
            return;
        }
        if ((operation & 0xf7) == 0x22) {
            const unsigned index = (operation >> 3) & 1;
            Shift(index, index, 1, false);
            return;
        }
        const unsigned source = operation >> 4, kind = operation & 7;
        if (source >= 4 && (kind == 0 || kind >= 4) && kind < 6) {
            AddSubCompare(kind, destination, FromWord(inputs[source - 4]), scaling);
            return;
        }
        ExecuteUncommon(operation, scaling);
    }

private:
    // A multiply's low bits: 1 rounds, 2 adds the destination, 4 negates the product.
    int64_t Product(int64_t destination, uint32_t left, uint32_t right, uint8_t operation, int scaling) noexcept {
        int64_t product = 2 * Signed(left, 0x800000) * Signed(right, 0x800000);
        if (operation & 4) product = -product;
        int64_t result = (operation & 2) ? destination + product : product;
        if (operation & 1) result = Rounded(result, unsigned(24 - scaling));
        return Publish(result, scaling, operation & 1);
    }

    int ScaleShift() const {
        const unsigned mode = (status >> 10) & 3;
        constexpr uint32_t other_arithmetic_modes = (1u << 14) | (1u << 17);
        if (mode == 3 || (status & other_arithmetic_modes))
            throw std::invalid_argument("Unsupported GP DSP arithmetic mode");
        return mode == 1 ? -1 : mode == 2 ? 1 : 0;
    }

    // The rest of table 12-16: less common in the effects programs, so out of the hot path.
#if defined(__clang__) || defined(__GNUC__)
    [[gnu::noinline]]
#endif
    void ExecuteUncommon(uint8_t operation, int scaling) {
        int64_t& destination = accumulators[(operation >> 3) & 1];
        const int64_t other = accumulators[((operation >> 3) & 1) ^ 1];
        const unsigned source = operation >> 4, kind = operation & 7;
        if (source >= 4) {
            const uint32_t input = inputs[source - 4];
            if (kind == 1) destination = FromWord(input);
            else if (kind == 7) CompareMagnitude(destination, FromWord(input), scaling);
            else Logical(kind, destination, input);
            return;
        }
        switch (operation & 0x77) {
        case 0x01: destination = other; return;                                       // TFR
        case 0x02: Add(destination, destination >> 1, other, 0, scaling); return;      // ADDR
        case 0x03: Publish(destination, scaling, false, false); return;                // TST
        case 0x05: AddSubCompare(5, destination, other, scaling); return;              // CMP
        case 0x06: Subtract(destination, destination >> 1, other, 0, scaling); return; // SUBR
        case 0x07: CompareMagnitude(destination, other, scaling); return;              // CMPM
        case 0x10: AddSubCompare(0, destination, other, scaling); return;              // ADD
        case 0x11:                                                                     // RND
            destination = Publish(Rounded(destination, unsigned(24 - scaling)), scaling, true);
            return;
        case 0x12: case 0x16: {                                                        // ADDL, SUBL
            const int64_t doubled = Signed(uint64_t(destination) << 1, kAccumulatorSign);
            const bool overflow = doubled != destination * 2;
            if (kind == 2) Add(destination, doubled, other, 0, scaling);
            else Subtract(destination, doubled, other, 0, scaling);
            if (overflow) status |= kOverflow | kLimit;
            return;
        }
        case 0x14: AddSubCompare(4, destination, other, scaling); return;              // SUB
        case 0x15: {                                                                   // MAX, MAXM: A into B
            const int64_t a = accumulators[0], b = accumulators[1];
            const bool transfer = operation & 8 ? a >= b : Magnitude(a) >= Magnitude(b);
            if (transfer) accumulators[1] = a;
            SetCarry(!transfer);
            return;
        }
        case 0x17:                                                                     // NOT
            SetMiddle(destination, ~Middle(destination));
            return;
        case 0x20: case 0x30: AddSubCompare(0, destination, Pair(source), scaling); return;
        case 0x24: case 0x34: AddSubCompare(4, destination, Pair(source), scaling); return;
        case 0x21: case 0x31:                                                          // ADC
            Add(destination, destination, Pair(source), status & kCarry, scaling);
            return;
        case 0x25: case 0x35:                                                          // SBC
            Subtract(destination, destination, Pair(source), status & kCarry, scaling);
            return;
        case 0x23: case 0x27: {                                                        // LSR, ROR
            const uint32_t middle = Middle(destination), carried = kind == 7 ? (status & kCarry) << 23 : 0;
            SetCarry(middle & 1);
            SetMiddle(destination, middle >> 1 | carried);
            return;
        }
        case 0x33: case 0x37: {                                                        // LSL, ROL
            const uint32_t middle = Middle(destination), carried = kind == 7 ? status & kCarry : 0;
            SetCarry(middle >> 23 & 1);
            SetMiddle(destination, middle << 1 | carried);
            return;
        }
        case 0x26:                                                                     // ABS
            destination = Publish(destination < 0 ? -destination : destination, scaling);
            return;
        case 0x36: destination = Publish(-destination, scaling); return;               // NEG
        case 0x32: {                                                                   // ASL
            const unsigned index = (operation >> 3) & 1;
            Shift(index, index, 1, true);
            return;
        }
        }
        char text[48];
        std::snprintf(text, sizeof(text), "Unsupported GP parallel arithmetic opcode %02X", unsigned(operation));
        throw std::invalid_argument(text);
    }

    static uint32_t Middle(int64_t accumulator) noexcept { return uint32_t(accumulator >> 24) & kWordMask; }

    // A logical result replaces bits 24-47 only.
    void SetMiddle(int64_t& destination, uint32_t middle) noexcept {
        middle &= kWordMask;
        const uint64_t kept = uint64_t(destination) & ~(uint64_t(kWordMask) << 24);
        destination = Signed(kept | uint64_t(middle) << 24, kAccumulatorSign);
        status &= ~(kOverflow | kZero | kNegative);
        if (!middle) status |= kZero;
        if (middle & 0x800000) status |= kNegative;
    }

    void Logical(unsigned kind, int64_t& destination, uint32_t operand) noexcept {
        const uint32_t middle = Middle(destination);
        SetMiddle(destination, kind == 2 ? middle | operand : kind == 3 ? middle ^ operand : middle & operand);
    }

    // X (source 2) or Y (source 3) as one 48-bit operand
    int64_t Pair(unsigned source) const noexcept {
        const unsigned low = source == 2 ? 0 : 1;
        return FromWord(inputs[low + 2]) + int64_t(inputs[low] & kWordMask);
    }

    static int64_t Magnitude(int64_t value) noexcept { return value < 0 ? -value : value; }

    void CompareMagnitude(int64_t destination, int64_t operand, int scaling) noexcept {
        const int64_t left = Magnitude(destination), right = Magnitude(operand);
        SetCarry(left < right);
        Publish(left - right, scaling);
    }

    void Add(int64_t& destination, int64_t left, int64_t right, uint32_t carry, int scaling) noexcept {
        SetCarry((uint64_t(left) & kAccumulatorMask) + (uint64_t(right) & kAccumulatorMask) + carry > kAccumulatorMask);
        destination = Publish(left + right + carry, scaling);
    }

    void Subtract(int64_t& destination, int64_t left, int64_t right, uint32_t borrow, int scaling) noexcept {
        SetCarry((uint64_t(left) & kAccumulatorMask) < (uint64_t(right) & kAccumulatorMask) + borrow);
        destination = Publish(left - right - borrow, scaling);
    }

    void AddSubCompare(unsigned kind, int64_t& destination, int64_t operand, int scaling) {
        const auto left = uint64_t(destination) & kAccumulatorMask;
        const auto right = uint64_t(operand) & kAccumulatorMask;
        switch (kind) {
        case 0:
            SetCarry(left + right > kAccumulatorMask);
            destination = Publish(destination + operand, scaling);
            return;
        case 4:
            SetCarry(left < right);
            destination = Publish(destination - operand, scaling);
            return;
        case 5:
            SetCarry(left < right);
            Publish(destination - operand, scaling);
            return;
        default:
            throw std::invalid_argument("Unsupported GP sum or comparison opcode");
        }
    }

    int64_t Rounded(int64_t value, unsigned shift) const noexcept {
        const int64_t unit = int64_t{1} << shift;
        const int64_t fraction = value & (unit - 1);
        const int64_t floor = value - fraction;
        const bool tie_up = (status & (1u << 21)) || (floor & unit);
        return floor + (fraction > unit / 2 || (fraction == unit / 2 && tie_up) ? unit : 0);
    }

    void SetCarry(bool carry) noexcept {
        status = (status & ~kCarry) | uint32_t(carry);
    }

    int64_t Publish(int64_t value, int scaling, bool rounded = false, bool saturate = true) noexcept {
        int64_t result = Signed(uint64_t(value), kAccumulatorSign);
        const bool outside = result != value;
        status &= ~(kOverflow | kZero | kNegative | kUnnormalized | kExtension);
        if (outside) status |= kOverflow | kLimit;
        if (saturate && (status & (1u << 20))) {
            constexpr int64_t limit = int64_t{1} << 47;
            if (result < -limit || result >= limit) {
                result = result < 0 ? -limit : limit - (rounded ? kWordUnit : 1);
                status |= kOverflow | kLimit;
            }
        }
        if (!result) status |= kZero;
        if (result < 0) status |= kNegative;
        const int64_t integer = result >> (47 - scaling);
        if (integer != 0 && integer != -1) status |= kExtension;
        if (((result ^ (result >> 1)) & (int64_t{1} << (46 - scaling))) == 0)
            status |= kUnnormalized;
        return result;
    }
};

} // namespace temp_recomp
