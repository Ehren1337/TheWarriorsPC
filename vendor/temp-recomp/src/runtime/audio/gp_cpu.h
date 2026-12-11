// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include "gp_data_alu.h"
#include "gp_scratch_dma.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <stdexcept>

namespace temp_recomp {

// DSP56300 register and instruction encodings follow the Family Manual,
// chapters 12 and 13. The peripheral supplies the platform's X-port behavior.
// DecodeCache=false keeps the original per-step classification; the dispatch
// test uses it as the reference for the cached forms.
template<class Peripheral, bool DecodeCache = true>
class AudioGpCpu {
    template<class, bool> friend class AudioGpCpu;
    static constexpr uint32_t kMask = 0xffffff;
    static constexpr uint32_t kLoopFlag = 1u << 15;
    static constexpr uint32_t kStatusRegister = 0x39;
    using Space = AudioGpMemory::Space;

    struct Loop {
        uint32_t first, last, remaining;
    };

    AudioGpMemory& memory_;
    Peripheral& peripheral_;
    AudioGpDataAlu alu_;
    std::array<uint32_t, 8> address_{};
    std::array<uint32_t, 8> offset_{};
    std::array<uint32_t, 8> modifier_{};
    std::array<uint32_t, 15> returns_{};
    std::array<Loop, 7> loops_{};
    // Dispatch form of the word last executed at each program address. The
    // form is a pure function of the word and is re-derived when it differs,
    // so overlays loaded by DMA need no invalidation.
    enum class Form : uint8_t { Unknown, Alu, RegisterMove, Immediate, LoadX, LoadY, StoreX, StoreY, DualMove,
                                DisplacedMove, Other };
    struct Decoded { uint32_t word = UINT32_MAX; Form form = Form::Unknown; };
    std::array<Decoded, 0x1000> decoded_{};
    unsigned stack_size_ = 0;
    unsigned loop_size_ = 0;
    uint32_t repeat_ = 0;
    uint32_t pc_ = 0;

    static int32_t Signed(uint32_t bits, unsigned width) noexcept {
        return int32_t(AudioGpDataAlu::Signed(bits, uint64_t{1} << (width - 1)));
    }

    uint32_t Read(Space space, uint32_t address) {
        if (space == Space::X && address >= 0xffff80) return peripheral_.Read(address);
        return memory_.Word(space, address);
    }

    void Write(Space space, uint32_t address, uint32_t value) {
        value &= kMask;
        if (space == Space::X && address >= 0xffff80) peripheral_.Write(address, value);
        else memory_.Word(space, address) = value;
    }

    uint32_t Fetch() { return memory_.Word(Space::Program, pc_++); }

    uint32_t ReadRegister(unsigned reg) {
        switch (reg) {
        case 4: case 5: case 6: case 7:
            return alu_.inputs[(reg & 1) * 2 + ((reg & 2) >> 1)];
        case 8: case 9:
            return uint32_t(alu_.accumulators[reg & 1]) & kMask;
        case 10: case 11:
            return uint32_t(alu_.accumulators[reg & 1] >> 48) & kMask;
        case 12: case 13:
            return uint32_t(alu_.accumulators[reg & 1] >> 24) & kMask;
        case 14: case 15:
            return alu_.ReadAccumulator(reg & 1);
        case kStatusRegister:
            return alu_.status;
        default:
            if (reg >= 16 && reg < 24) return address_[reg & 7];
            if (reg >= 24 && reg < 32) return offset_[reg & 7];
            if (reg >= 32 && reg < 40) return modifier_[reg & 7];
            throw std::invalid_argument("Unsupported GP register read");
        }
    }

    void WriteRegister(unsigned reg, uint32_t value) {
        value &= kMask;
        switch (reg) {
        case 4: case 5: case 6: case 7:
            alu_.inputs[(reg & 1) * 2 + ((reg & 2) >> 1)] = value;
            return;
        case 8: case 9: case 10: case 11: case 12: case 13: {
            constexpr unsigned shifts[]{0, 48, 24};
            const unsigned shift = shifts[(reg - 8) / 2];
            const uint64_t mask = uint64_t(shift == 48 ? 0xff : kMask) << shift;
            auto& operand = alu_.accumulators[reg & 1];
            const auto bits = (uint64_t(operand) & ~mask) | ((uint64_t(value) << shift) & mask);
            operand = AudioGpDataAlu::Signed(bits, AudioGpDataAlu::kAccumulatorSign);
            return;
        }
        case 14: case 15:
            alu_.accumulators[reg & 1] = AudioGpDataAlu::FromWord(value);
            return;
        case kStatusRegister:
            alu_.status = value;
            return;
        default:
            if (reg >= 16 && reg < 24) { address_[reg & 7] = value; return; }
            if (reg >= 24 && reg < 32) { offset_[reg & 7] = value; return; }
            if (reg >= 32 && reg < 40) { modifier_[reg & 7] = value; return; }
            throw std::invalid_argument("Unsupported GP register write");
        }
    }

    uint32_t Displace(unsigned reg, int32_t offset) const {
        if (modifier_[reg] != kMask) throw std::invalid_argument("Unsupported GP modulo addressing");
        return (address_[reg] + uint32_t(offset)) & kMask;
    }

    uint32_t Effective(unsigned encoding) {
        const unsigned reg = encoding & 7;
        const auto current = address_[reg];
        switch (encoding >> 3) {
        case 0: address_[reg] = Displace(reg, -Signed(offset_[reg], 24)); return current;
        case 1: address_[reg] = Displace(reg, Signed(offset_[reg], 24)); return current;
        case 2: address_[reg] = Displace(reg, -1); return current;
        case 3: address_[reg] = Displace(reg, 1); return current;
        case 4: return current;
        case 5: return Displace(reg, Signed(offset_[reg], 24));
        case 6: if (!reg) return Fetch(); break;
        case 7: address_[reg] = Displace(reg, -1); return address_[reg];
        }
        throw std::invalid_argument("Unsupported GP effective address");
    }

    void Move(Space space, uint32_t address, unsigned reg, bool load, uint8_t operation = 0) {
        const auto value = load ? Read(space, address) : ReadRegister(reg);
        if (operation) alu_.ExecuteParallel(operation);
        if (load) WriteRegister(reg, value);
        else Write(space, address, value);
    }

    void Parallel(uint32_t op) {
        const auto operation = uint8_t(op);
        if (op == (0x200000u | operation)) {
            if (operation) alu_.ExecuteParallel(operation);
        } else if ((op & 0xffe000) == 0x202000) {  // IFcc, and IFcc.U which also sets the condition codes
            if (!operation || !Condition((op >> 8) & 15)) return;
            const auto status = alu_.status;
            alu_.ExecuteParallel(operation);
            if (!(op & 0x1000)) alu_.status = status;
        } else if ((op & 0xfc0000) == 0x200000) {
            const auto source = ReadRegister((op >> 13) & 31);
            if (operation) alu_.ExecuteParallel(operation);
            WriteRegister((op >> 8) & 31, source);
        } else if ((op & 0xe00000) == 0x200000) {
            const unsigned reg = (op >> 16) & 31;
            auto immediate = (op >> 8) & 255;
            if ((reg >= 4 && reg <= 7) || reg == 14 || reg == 15) immediate <<= 16;
            if (operation) alu_.ExecuteParallel(operation);
            WriteRegister(reg, immediate);
        } else if ((op & 0xc00000) == 0x400000) {
            const auto space = op & 0x080000 ? Space::Y : Space::X;
            const unsigned reg = ((op >> 17) & 24) | ((op >> 16) & 7);
            const unsigned encoding = (op >> 8) & 63;
            const bool load = (op & 0x8000) != 0;
            const bool indirect = (op & 0x4000) != 0;
            if (indirect && encoding == 0x34 && load) {
                const auto immediate = Fetch();
                if (operation) alu_.ExecuteParallel(operation);
                WriteRegister(reg, immediate);
            } else {
                Move(space, indirect ? Effective(encoding) : encoding, reg, load, operation);
            }
        } else if ((op & 0xffff00) == 0xf09800) {
            // X0 and Y0 are loaded only after the arithmetic reads their old values.
            const auto x = Read(Space::X, Effective(0x18));
            const auto y = Read(Space::Y, Effective(0x1c));
            alu_.ExecuteParallel(operation);
            WriteRegister(4, x);
            WriteRegister(6, y);
        } else {
            throw std::invalid_argument("Unsupported GP parallel move opcode");
        }
    }

    void Call(uint32_t target) {
        if (stack_size_ + 2 * loop_size_ >= returns_.size()) throw std::overflow_error("GP DSP stack overflow");
        returns_[stack_size_++] = pc_;
        pc_ = target;
    }

    void LoopRelative(unsigned count, uint32_t start) {
        const auto displacement = Signed(Fetch(), 24);
        if (loop_size_ >= loops_.size() || stack_size_ + 2 * loop_size_ + 2 > returns_.size())
            throw std::overflow_error("GP DSP loop stack overflow");
        loops_[loop_size_++] = {pc_, (start + uint32_t(displacement)) & kMask, count ? count : kMask + 1};
        alu_.status |= kLoopFlag;
    }

    bool Condition(unsigned condition) const noexcept {
        const bool carry = (alu_.status & AudioGpDataAlu::kCarry) != 0;
        const bool zero = (alu_.status & AudioGpDataAlu::kZero) != 0;
        const bool negative = (alu_.status & AudioGpDataAlu::kNegative) != 0;
        const bool overflow = (alu_.status & AudioGpDataAlu::kOverflow) != 0;
        const bool less = negative != overflow;
        const bool normalized = zero || !(alu_.status & (AudioGpDataAlu::kUnnormalized | AudioGpDataAlu::kExtension));
        switch (condition) {
        case 0: return !carry;
        case 1: return !less;
        case 2: return !zero;
        case 3: return !negative;
        case 4: return !normalized;
        case 5: return (alu_.status & AudioGpDataAlu::kExtension) == 0;
        case 6: return (alu_.status & AudioGpDataAlu::kLimit) == 0;
        case 7: return !zero && !less;
        case 8: return carry;
        case 9: return less;
        case 10: return zero;
        case 11: return negative;
        case 12: return normalized;
        case 13: return (alu_.status & AudioGpDataAlu::kExtension) != 0;
        case 14: return (alu_.status & AudioGpDataAlu::kLimit) != 0;
        case 15: return zero || less;
        }
        return false;
    }

    void Control(uint32_t op, uint32_t start) {
        const auto bits = [op](uint32_t mask, uint32_t expected) { return (op & mask) == expected; };
        if (!op) return;
        if (op == 0x00000c) {
            if (!stack_size_) throw std::underflow_error("GP DSP return stack is empty");
            pc_ = returns_[--stack_size_];
        } else if (op == 0x0bf080) {
            const auto target = Fetch();
            Call(target);
        } else if (op == 0x0d1080 || op == 0x0d10c0 || bits(0xfffff0, 0x0d1040)) {
            const auto target = (start + uint32_t(Signed(Fetch(), 24))) & kMask;
            if (op == 0x0d1080) Call(target);
            else if (op == 0x0d10c0 || Condition(op & 15)) pc_ = target;
        } else if (bits(0xfffc20, 0x050800) || bits(0xfffc20, 0x050c00) || bits(0xff0c20, 0x050400)) {
            // BSR, BRA and Bcc with a 9-bit displacement.
            const auto target = (start + uint32_t(Signed(((op >> 1) & 0x1e0) | (op & 31), 9))) & kMask;
            if (bits(0xfffc20, 0x050800)) Call(target);
            else if (bits(0xfffc20, 0x050c00) || Condition((op >> 12) & 15)) pc_ = target;
        } else if (bits(0xffc0c0, 0x0cc000) || bits(0xffc0c0, 0x0cc080) || bits(0xff40c0, 0x0a0080)) {
            const auto bit = op & 31;
            if (bit >= 24) throw std::invalid_argument("Invalid GP branch bit");
            const unsigned operand = (op >> 8) & 63;
            const bool relative = (op >> 16) == 0x0c;
            const bool reg = relative && (op & 0x80);
            const bool port = relative ? !reg : (op & 0x8000) != 0;
            const auto value = reg ? ReadRegister(operand) : Read(Space::X, (port ? 0xffffc0u : 0) | operand);
            const auto extension = Fetch();
            if (((value >> bit) & 1) == ((op >> 5) & 1))
                pc_ = relative ? (start + uint32_t(Signed(extension, 24))) & kMask : extension;
        } else if (bits(0xffc0c0, 0x0ac040)) {
            const auto bit = op & 31;
            if (bit >= 24) throw std::invalid_argument("Invalid GP register bit");
            const unsigned reg = (op >> 8) & 63;
            const uint32_t value = ReadRegister(reg), mask = 1u << bit;
            alu_.status = (alu_.status & ~AudioGpDataAlu::kCarry) | ((value & mask) != 0);
            WriteRegister(reg, op & 32 ? value | mask : value & ~mask);
        } else if (bits(0xff00f0, 0x060090)) {
            LoopRelative(((op >> 8) & 255) | ((op & 15) << 8), start);
        } else if (bits(0xffc0ff, 0x06c010)) {
            LoopRelative(ReadRegister((op >> 8) & 63), start);
        } else if (bits(0xff00f0, 0x0600a0) || bits(0xffc0ff, 0x06c020)) {
            const auto count = bits(0xff00f0, 0x0600a0) ? ((op >> 8) & 255) | ((op & 15) << 8) :
                ReadRegister((op >> 8) & 63);
            repeat_ = count ? count : kMask + 1;
        } else if (bits(0xffc0c0, 0x014080)) {
            alu_.ExecuteImmediate(uint8_t(op), (op >> 8) & 63);
        } else if (bits(0xfffff0, 0x0140c0)) {
            alu_.ExecuteImmediate(uint8_t(op), Fetch());
        } else if (bits(0xffffc0, 0x0141c0)) {
            alu_.MultiplyImmediate(uint8_t(op), Fetch());
        } else if (bits(0xffffc0, 0x0c1e40) && (op & 0x0c)) {
            // ASL and ASR by the six low bits of A1, B1, X0, Y0, X1 or Y1
            const unsigned count = (op >> 1) & 7;
            alu_.Shift(op & 1, (op >> 4) & 1, (count < 4 ? ReadRegister(10 + count) : alu_.inputs[count - 4]) & 63,
                       !(op & 32));
        } else if (bits(0xffff00, 0x0c1c00) || bits(0xffff00, 0x0c1d00)) {
            alu_.Shift(op & 1, (op >> 7) & 1, (op >> 1) & 63, (op & 0x100) != 0);
        } else if (op == 0x0c1ff8) {
            alu_.CompareUnsigned(0, ReadRegister(4));
        } else if (bits(0xff00ff, 0x0000f8) || bits(0xff00ff, 0x0000b8)) {
            const auto value = (op & 0xff00);
            if (op & 0x40) alu_.status |= value;
            else alu_.status &= ~0xff00u | value;
        } else if (bits(0xfe0080, 0x020080)) {
            const auto reg = (op >> 8) & 7;
            const auto displacement = ((op >> 10) & 126) | ((op >> 6) & 1);
            Move(op & 32 ? Space::Y : Space::X, Displace(reg, Signed(displacement, 7)), op & 15, (op & 16) != 0);
        } else if (bits(0xfff880, 0x0a7080) || bits(0xfff880, 0x0b7080)) {
            const auto reg = (op >> 8) & 7;
            const auto address = Displace(reg, Signed(Fetch(), 24));
            Move(op & 0x010000 ? Space::Y : Space::X, address, op & 63, (op & 64) != 0);
        } else if (bits(0xffc000, 0x040000) && !(op & 0xc000)) {
            const auto displacement = ((op >> 7) & 0x70) | ((op >> 4) & 15);
            WriteRegister(16 + (op & 15), Displace((op >> 8) & 7, Signed(displacement, 7)));
        } else if (bits(0xff40e0, 0x0440a0)) {
            const unsigned data_reg = (op >> 8) & 63, control_reg = 32 + (op & 31);
            const bool to_control = (op & 0x8000) != 0;
            WriteRegister(to_control ? control_reg : data_reg, ReadRegister(to_control ? data_reg : control_reg));
        } else if (bits(0xffffe0, 0x05f420)) {
            WriteRegister(32 + (op & 31), Fetch());
        } else if (bits(0xffc080, 0x07c080)) {
            Move(Space::Program, Effective((op >> 8) & 63), op & 63, true);
        } else if (bits(0xffffc0, 0x08f480) || bits(0xffffc0, 0x07f400)) {
            const auto address = (op >> 16 == 8 ? 0xffffc0u : 0xffff80u) | (op & 63);
            Write(Space::X, address, Fetch());
        } else if (bits(0xffc0c0, 0x08c000)) {
            Write(Space::X, 0xffffc0u | (op & 63), ReadRegister((op >> 8) & 63));
        } else {
            char text[48];
            std::snprintf(text, sizeof(text), "Unsupported GP instruction %06X", unsigned(op));
            throw std::invalid_argument(text);
        }
    }

    // Mirrors the first matching test of Parallel and Control for the forms
    // that dispatch directly. No earlier Control test accepts 0x02/0x03 words.
    static Form Classify(uint32_t op) noexcept {
        if (op < 0x100000) return (op & 0xfe0080) == 0x020080 ? Form::DisplacedMove : Form::Other;
        if (op == (0x200000u | uint8_t(op))) return Form::Alu;
        if ((op & 0xffe000) == 0x202000) return Form::Other;
        if ((op & 0xfc0000) == 0x200000) return Form::RegisterMove;
        if ((op & 0xe00000) == 0x200000) return Form::Immediate;
        if ((op & 0xc00000) == 0x400000) {
            if ((op & 0x4000) && ((op >> 8) & 63) == 0x34 && (op & 0x8000)) return Form::Other;
            // Space and direction are fixed per form, so each arm inlines its own
            // memory bank and load or store path.
            const bool y = (op & 0x080000) != 0, load = (op & 0x8000) != 0;
            return load ? (y ? Form::LoadY : Form::LoadX) : (y ? Form::StoreY : Form::StoreX);
        }
        if ((op & 0xffff00) == 0xf09800) return Form::DualMove;
        return Form::Other;
    }

    // The Parallel memory-move branch with its space and direction fixed.
    template<Space MemorySpace, bool Load>
    void MemoryMove(uint32_t op, uint8_t operation) {
        const unsigned reg = ((op >> 17) & 24) | ((op >> 16) & 7);
        const unsigned encoding = (op >> 8) & 63;
        Move(MemorySpace, op & 0x4000 ? Effective(encoding) : encoding, reg, Load, operation);
    }

    // Bodies match the corresponding Parallel and Control branches exactly.
    void Execute(uint32_t op, uint32_t start) {
        Form form = Form::Other;
        if (DecodeCache && start < decoded_.size()) {
            auto& decoded = decoded_[start];
            if (decoded.word != op) decoded = {op, Classify(op)};
            form = decoded.form;
        }
        const auto operation = uint8_t(op);
        switch (form) {
        case Form::Alu:
            alu_.ExecuteParallel(operation);
            return;
        case Form::RegisterMove: {
            const auto source = ReadRegister((op >> 13) & 31);
            if (operation) alu_.ExecuteParallel(operation);
            WriteRegister((op >> 8) & 31, source);
            return;
        }
        case Form::Immediate: {
            const unsigned reg = (op >> 16) & 31;
            auto immediate = (op >> 8) & 255;
            if ((reg >= 4 && reg <= 7) || reg == 14 || reg == 15) immediate <<= 16;
            if (operation) alu_.ExecuteParallel(operation);
            WriteRegister(reg, immediate);
            return;
        }
        case Form::LoadX: MemoryMove<Space::X, true>(op, operation); return;
        case Form::LoadY: MemoryMove<Space::Y, true>(op, operation); return;
        case Form::StoreX: MemoryMove<Space::X, false>(op, operation); return;
        case Form::StoreY: MemoryMove<Space::Y, false>(op, operation); return;
        case Form::DualMove: {
            const auto x = Read(Space::X, Effective(0x18));
            const auto y = Read(Space::Y, Effective(0x1c));
            alu_.ExecuteParallel(operation);
            WriteRegister(4, x);
            WriteRegister(6, y);
            return;
        }
        case Form::DisplacedMove: {
            const auto reg = (op >> 8) & 7;
            const auto displacement = ((op >> 10) & 126) | ((op >> 6) & 1);
            Move(op & 32 ? Space::Y : Space::X, Displace(reg, Signed(displacement, 7)), op & 15, (op & 16) != 0);
            return;
        }
        case Form::Unknown:
        case Form::Other:
            break;
        }
        if (op >= 0x100000) Parallel(op);
        else Control(op, start);
    }

public:
    AudioGpCpu(AudioGpMemory& memory, Peripheral& peripheral) : memory_(memory), peripheral_(peripheral) {
        modifier_.fill(kMask);
    }

    uint32_t Position() const noexcept { return pc_; }

    // Architectural state only; the decode cache is excluded.
    template<class Other>
    bool SameState(const Other& other) const noexcept {
        const auto same_loops = std::equal(loops_.begin(), loops_.end(), other.loops_.begin(),
            [](const auto& a, const auto& b) { return a.first == b.first && a.last == b.last && a.remaining == b.remaining; });
        return alu_.inputs == other.alu_.inputs && alu_.accumulators == other.alu_.accumulators &&
            alu_.status == other.alu_.status && address_ == other.address_ && offset_ == other.offset_ &&
            modifier_ == other.modifier_ && returns_ == other.returns_ && same_loops &&
            stack_size_ == other.stack_size_ && loop_size_ == other.loop_size_ && repeat_ == other.repeat_ &&
            pc_ == other.pc_;
    }

    void Step() {
        const uint32_t start = pc_;
        const auto instruction = Fetch();
        const bool repeat = repeat_ != 0;
        Execute(instruction, start);

        if (repeat && --repeat_) {
            pc_ = start;
            return;
        }
        if (loop_size_ && pc_ == loops_[loop_size_ - 1].last + 1) {
            auto& loop = loops_[loop_size_ - 1];
            if (--loop.remaining) pc_ = loop.first;
            else if (!--loop_size_) alu_.status &= ~kLoopFlag;
        }
    }
};

} // namespace temp_recomp
