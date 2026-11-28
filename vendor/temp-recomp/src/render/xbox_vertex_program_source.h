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
// Carried forward from the project's bundled runtime/xdk/vertex_program_source.h.
#pragma once
#include "xbox_vertex_instructions.h"
#include "native_shader_state.h"
#include "xbox_vertex_constants.h"

namespace xdk {
// Adapter only: preserves the existing source decoder, including ignored words,
// truncated tails, paired writes, scalar splats, output aliases and end markers.
class SourceVertexInstructions final : public gpu::VertexInstructionReader {
    std::span<const uint32_t> words_;
    static uint8_t Mask(uint32_t v){return uint8_t((v&1)<<3|(v&2)<<1|(v&4)>>1|(v&8)>>3);}
public:
    explicit SourceVertexInstructions(std::span<const uint32_t> words):words_(words){}
    size_t Size() const override{return words_.size()/4;}
    gpu::VertexInstruction Read(size_t index) const override {
        using namespace gpu;
        const uint32_t* t=words_.data()+index*4;
        auto f=[&](int sub,int bit,int len){return(t[sub]>>bit)&((1u<<len)-1);};
        VertexInstruction i;
        uint32_t mac=f(1,21,4),ilu=f(1,25,3);
        i.vector=mac>=14?VertexVectorOp::Zero:VertexVectorOp(mac);
        i.scalar=VertexScalarOp(ilu);
        auto operand=[&](int which){
            VertexOperand o;uint32_t reg,mux;
            if(which==0){o.negate=f(1,8,1);o.lanes={uint8_t(f(1,6,2)),uint8_t(f(1,4,2)),uint8_t(f(1,2,2)),uint8_t(f(1,0,2))};reg=f(2,28,4);mux=f(2,26,2);}
            else if(which==1){o.negate=f(2,25,1);o.lanes={uint8_t(f(2,23,2)),uint8_t(f(2,21,2)),uint8_t(f(2,19,2)),uint8_t(f(2,17,2))};reg=f(2,13,4);mux=f(2,11,2);}
            else{o.negate=f(2,10,1);o.lanes={uint8_t(f(2,8,2)),uint8_t(f(2,6,2)),uint8_t(f(2,4,2)),uint8_t(f(2,2,2))};reg=f(2,0,2)<<2|f(3,30,2);mux=f(3,28,2);if(ilu>=2&&ilu<=6)o.lanes[1]=o.lanes[2]=o.lanes[3]=o.lanes[0];}
            if(mux==1){o.kind=reg==12?VertexOperandKind::Position:VertexOperandKind::Temporary;o.index=uint8_t(reg);}
            else if(mux==2){o.kind=VertexOperandKind::Input;o.index=uint8_t(f(1,9,4));}
            else{o.kind=VertexOperandKind::Constant;o.index=uint8_t(f(1,13,8));o.relative=f(3,1,1);}
            return o;
        };
        i.a=operand(0);i.b=operand(1);i.c=operand(2);
        uint32_t r=f(3,20,4),omask=f(3,12,4),vm=f(3,24,4),sm=f(3,16,4),sr=mac?1:r;
        if(ilu&&r==1)vm=0;
        if(mac&&mac!=13&&r<=12)i.vector_write={uint8_t(r),Mask(vm)};
        if(ilu&&sr<=12)i.scalar_write={uint8_t(sr),Mask(sm)};
        bool use_ilu=f(3,2,1)==1;
        if(omask&&f(3,11,1)&&((use_ilu&&ilu)||(!use_ilu&&mac&&mac!=13))){
            constexpr VertexOutput outputs[16]={VertexOutput::Position,VertexOutput::None,VertexOutput::None,VertexOutput::Diffuse,VertexOutput::Specular,VertexOutput::Fog,VertexOutput::PointSize,VertexOutput::BackDiffuse,VertexOutput::BackSpecular,VertexOutput::Tex0,VertexOutput::Tex1,VertexOutput::Tex2,VertexOutput::Tex3,VertexOutput::None,VertexOutput::None,VertexOutput::None};
            i.output=outputs[f(3,3,8)&15];i.output_mask=Mask(omask);i.output_scalar=use_ilu;
            // Fog's packed lane-count output is a source convention, not a native mask.
            if(i.output==VertexOutput::Fog){uint32_t count=0;for(uint32_t m=omask;m;m>>=1)count+=m&1;i.output_mask=uint8_t((1u<<count)-1);}
        }
        i.end=f(3,0,1);return i;
    }
};
// Ownership of the original raw vector moves here; no decoded/raw payload copy.
class SourceVertexProgram final:public gpu::VertexProgram {
    std::vector<uint32_t> words_;
    uint64_t key_;
    const gpu::VertexConstantLayout constants_;
public:
    explicit SourceVertexProgram(std::vector<uint32_t>&& words):words_(std::move(words)),key_(gpu::Hash(words_.data(),words_.size()*4)|1),constants_(SourceVertexInstructions(words_)){}
    size_t Size()const override{return words_.size()/4;}
    gpu::VertexInstruction Read(size_t n)const override{return SourceVertexInstructions(words_).Read(n);}
    uint64_t Key()const override{return key_;}
    const gpu::VertexConstantLayout* ConstantLayout()const override{return &constants_;}
    std::span<const uint32_t> Words()const{return words_;}
};
inline std::span<const uint32_t> SourceVertexWords(const gpu::VertexShader& shader){
    if(const auto* source=dynamic_cast<const SourceVertexProgram*>(shader.native_program.get()))return source->Words();
    return shader.program;
}
inline void CaptureVertexProgram(gpu::VertexShader& shader,bool requested,bool supported){
    if(requested&&supported&&!shader.native_program&&!shader.program.empty()){
        shader.native_program=std::make_shared<SourceVertexProgram>(std::move(shader.program));
        shader.program.clear();
    }
}
} // namespace xdk
