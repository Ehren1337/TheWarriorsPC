/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <memory>
#include <vector>
#include <cstring>

namespace gpu {
// Semantic shader inputs. No source instruction words, bitfields or addresses.
// A producer retains its reader/storage through synchronous HLSL generation.
enum class VertexVectorOp : uint8_t { None,Move,Multiply,Add,MultiplyAdd,Dot3,DotHomogeneous,Dot4,Distance,Minimum,Maximum,Less,GreaterEqual,AddressFloor,Zero };
enum class VertexScalarOp : uint8_t { None,Move,Reciprocal,ReciprocalClamped,ReciprocalSqrt,ExponentParts,LogParts,Lit };
enum class VertexOperandKind : uint8_t { Temporary,Input,Constant,Position };
struct VertexOperand {
    VertexOperandKind kind=VertexOperandKind::Constant;
    uint8_t index=0;
    std::array<uint8_t,4> lanes{0,1,2,3};
    bool negate=false,relative=false;
    bool operator==(const VertexOperand&)const=default;
};
enum class VertexOutput : uint8_t { None,Position,Diffuse,Specular,BackDiffuse,BackSpecular,Fog,PointSize,Tex0,Tex1,Tex2,Tex3 };
struct VertexWrite {
    uint8_t temporary=0;
    uint8_t mask=0; // ordinary x/y/z/w bits 1/2/4/8; register12 aliases position
    bool operator==(const VertexWrite&)const=default;
};
struct VertexInstruction {
    VertexVectorOp vector=VertexVectorOp::None;
    VertexScalarOp scalar=VertexScalarOp::None;
    VertexOperand a,b,c;
    VertexWrite vector_write,scalar_write;
    VertexOutput output=VertexOutput::None;
    uint8_t output_mask=0;
    bool output_scalar=false,end=false;
    bool operator==(const VertexInstruction&)const=default;
};
class VertexInstructionReader {
public:
    virtual ~VertexInstructionReader()=default;
    virtual size_t Size() const=0;
    virtual VertexInstruction Read(size_t index) const=0;
};
class VertexInstructionSpan final : public VertexInstructionReader {
    std::span<const VertexInstruction> instructions_;
public:
    explicit VertexInstructionSpan(std::span<const VertexInstruction> instructions):instructions_(instructions){}
    size_t Size() const override{return instructions_.size();}
    VertexInstruction Read(size_t index) const override{return instructions_[index];}
};
struct VertexOperandUsage {
    bool a = false, b = false, c = false;
};

inline VertexOperandUsage UsedVertexOperands(const VertexInstruction& instruction) {
    VertexOperandUsage used{.c = instruction.scalar != VertexScalarOp::None};
    switch (instruction.vector) {
    case VertexVectorOp::Move: case VertexVectorOp::AddressFloor:
        used.a = true;
        break;
    case VertexVectorOp::Add:
        used.a = used.c = true;
        break;
    case VertexVectorOp::MultiplyAdd:
        used.a = used.b = used.c = true;
        break;
    case VertexVectorOp::Multiply: case VertexVectorOp::Dot3: case VertexVectorOp::DotHomogeneous:
    case VertexVectorOp::Dot4: case VertexVectorOp::Distance: case VertexVectorOp::Minimum:
    case VertexVectorOp::Maximum: case VertexVectorOp::Less: case VertexVectorOp::GreaterEqual:
        used.a = used.b = true;
        break;
    case VertexVectorOp::None: case VertexVectorOp::Zero:
        break;
    }
    return used;
}

// Visit operands used by emitted operations, including reads whose results are
// unused. This is not shader liveness/dead-code elimination.
template<class Visit>inline bool VisitVertexOperands(const VertexInstructionReader&program,Visit&&visit){
    for(size_t n=0;n<program.Size();++n){
        const auto i=program.Read(n);
        if(uint8_t(i.vector)>uint8_t(VertexVectorOp::Zero)||uint8_t(i.scalar)>uint8_t(VertexScalarOp::Lit))return false;
        const auto used = UsedVertexOperands(i);
        if ((used.a && !visit(i.a)) || (used.b && !visit(i.b)) || (used.c && !visit(i.c))) return false;
        if(i.end)break;
    }
    return true;
}
inline bool VertexInputUsage(const VertexInstructionReader&program,uint16_t&output){
    uint16_t used=0;
    if(!VisitVertexOperands(program,[&](const VertexOperand&o){
        if(uint8_t(o.kind)>uint8_t(VertexOperandKind::Position))return false;
        if(o.kind!=VertexOperandKind::Input)return true;
        if(o.index>=16)return false;used|=uint16_t(1u<<o.index);return true;
    }))return false;
    output=used;return true;
}
struct VertexConstantReads {
    std::array<uint64_t,3>fixed{};
    bool relative=false;
    bool operator==(const VertexConstantReads&)const=default;
    bool Contains(unsigned r)const noexcept{return r<192&&bool(fixed[r/64]>>(r%64)&1);}
    unsigned FixedCount()const noexcept{unsigned count=0;for(unsigned r=0;r<192;++r)count+=Contains(r);return count;}
    unsigned PrefixVectors()const noexcept{if(relative)return 192;for(unsigned r=192;r;--r)if(Contains(r-1))return r;return 0;}
    unsigned RequiredVectors()const noexcept{return relative?192:FixedCount();}
};
// Unknown operations/active constant indices leave output unchanged. Relative
// addressing can clamp to every bank entry: conservatively retain all192.
inline bool VertexConstantUsage(const VertexInstructionReader&program,VertexConstantReads&output){
    VertexConstantReads used;
    if(!VisitVertexOperands(program,[&](const VertexOperand&o){
        if(uint8_t(o.kind)>uint8_t(VertexOperandKind::Position))return false;
        if(o.kind!=VertexOperandKind::Constant)return true;
        if(o.index>=192)return false;
        if(o.relative)used.relative=true;else used.fixed[o.index/64]|=uint64_t(1)<<(o.index%64);
        return true;
    }))return false;
    output=used;return true;
}

// Discard decoding only for absent inputs, preserving all active nibble values.
inline uint64_t VertexInputDecode(uint16_t mask, uint64_t decode) {
    uint64_t result = 0;
    for (unsigned r = 0; r < 16; ++r)
        if (mask & (1u << r)) result |= decode & (UINT64_C(15) << (r * 4));
    return result;
}
// Immutable, independently owned program. A published shader object and its
// input layout must also remain immutable through all recorded consumers.
class VertexConstantLayout;
class VertexProgram : public VertexInstructionReader {
public:
    virtual uint64_t Key() const=0;
    virtual const VertexConstantLayout* ConstantLayout()const{return nullptr;}
    // Immutable owners can expose END metadata without constructing a layout.
    // Unknown readers retain the existing layout/checked instruction scan.
    virtual bool EndPrefix(size_t&)const noexcept{return false;}
    // Foreign readers keep live inspection. Owned immutable programs may retain
    // the same semantic result without revisiting instructions for every draw.
    virtual bool InputUsage(uint16_t&output)const{
        return VertexInputUsage(static_cast<const VertexInstructionReader&>(*this),output);
    }
};
inline bool VertexInputUsage(const VertexProgram&program,uint16_t&output){return program.InputUsage(output);}
// Copies a borrowed span or takes ownership of an existing vector. No decoder,
// guest memory, source handle or global program cache is needed by native clients.
std::shared_ptr<const VertexProgram> CreateNativeVertexProgram(std::span<const VertexInstruction>);
std::shared_ptr<const VertexProgram> CreateNativeVertexProgram(std::vector<VertexInstruction>&&);
inline bool UseNativeVertexPrograms(const char* value){return !value||std::strcmp(value,"1")==0;}

// Native clients need this header only, with no Xbox state, handles or memory.
std::string VertexProgramHlsl(const VertexInstructionReader& program,uint16_t regs,uint64_t decode=0);
inline void TrimVertexInputSignature(const VertexInstructionReader& program,
                                     uint16_t& regs, uint64_t& decode) {
    uint16_t used = 0;
    if (VertexInputUsage(program, used)) {
        regs &= used;
        decode = VertexInputDecode(regs, decode);
    }
}
// Canonical native input signature. Arithmetic, defaults for missing inputs,
// writes, end markers and compiler policy remain in the original emitter.
inline std::string CanonicalVertexProgramHlsl(const VertexInstructionReader& program,
                                             uint16_t regs, uint64_t decode = 0) {
    TrimVertexInputSignature(program, regs, decode);
    return VertexProgramHlsl(program, regs, decode);
}
} // namespace gpu
