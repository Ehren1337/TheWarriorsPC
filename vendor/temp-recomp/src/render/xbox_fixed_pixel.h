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
// Native fixed texture-stage expressions. No source opcodes or state indices.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <stdexcept>
namespace gpu {
enum class FixedPixelOp:uint8_t { Disable,First,Second,Multiply,Multiply2,Multiply4,Add,AddSigned,AddSigned2,Subtract,AddSmooth,BlendDiffuseAlpha,BlendCurrentAlpha,BlendTextureAlpha,BlendFactorAlpha,BlendTextureAlphaPremultiplied,MultiplyAlphaAddColor,MultiplyColorAddAlpha,MultiplyInverseAlphaAddColor,MultiplyInverseColorAddAlpha,Dot3,MultiplyAdd,Lerp,RetainCurrent };
enum class FixedPixelSource:uint8_t { Diffuse,Current,Texture,Factor,Specular,Temporary };
enum class FixedPixelOutput:uint8_t { Current,Temporary };
struct FixedPixelArgument { FixedPixelSource source=FixedPixelSource::Diffuse;bool alpha=false,invert=false;bool operator==(const FixedPixelArgument&)const=default; };
struct FixedPixelLane { FixedPixelOp operation=FixedPixelOp::Disable;std::array<FixedPixelArgument,3> inputs{};bool operator==(const FixedPixelLane&)const=default; }; // A,B,C
struct FixedPixelStage { FixedPixelLane color,alpha;FixedPixelOutput output=FixedPixelOutput::Current;bool projected=false,alpha_kill=false;bool operator==(const FixedPixelStage&)const=default; };
struct FixedPixelDescription { std::array<FixedPixelStage,4> stages{};bool vertex_projects=false;bool operator==(const FixedPixelDescription&)const=default; };
class FixedPixelProgram {
    FixedPixelDescription description_;
    uint8_t alpha_kill_mask_ = 0;
    uint8_t projected_mask_ = 0;
    uint8_t projection_prefix_ = 0;
    uint64_t key_=1469598103934665603ull;
public:
    explicit FixedPixelProgram(FixedPixelDescription description):description_(description){
        auto add=[&](uint8_t value){key_=(key_^value)*1099511628211ull;};
        for(const char* p="native-fixed-pixel-v1";*p;++p)add(uint8_t(*p));
        add(description.vertex_projects); // explicit source policy;native applications default to stage-local projection
        bool projection_active = true;
        uint8_t bit = 1;
        for(const auto& stage:description.stages){
            if (stage.alpha_kill) alpha_kill_mask_ |= bit;
            if (projection_active) {
                projection_prefix_ |= bit;
                if (stage.projected) projected_mask_ |= bit;
                // The shader key includes the first disabled stage.
                projection_active = stage.color.operation != FixedPixelOp::Disable;
            }
            bit <<= 1;
            for(const auto* lane:{&stage.color,&stage.alpha}){
                if(lane->operation>FixedPixelOp::RetainCurrent)throw std::invalid_argument("Invalid native fixed pixel operation");add(uint8_t(lane->operation));
                for(const auto& input:lane->inputs){if(input.source>FixedPixelSource::Temporary)throw std::invalid_argument("Invalid native fixed pixel input");add(uint8_t(input.source));add(input.alpha);add(input.invert);}
            }
            if(stage.output>FixedPixelOutput::Temporary)throw std::invalid_argument("Invalid native fixed pixel destination");add(uint8_t(stage.output));add(stage.projected);add(stage.alpha_kill);
        }
        key_|=1;
    }
    const FixedPixelDescription& Description()const noexcept{return description_;}
    uint64_t Key()const noexcept{return key_;}
    uint8_t AlphaKillMask() const noexcept { return alpha_kill_mask_; }
    uint8_t ProjectionMask(bool vertex_program) const noexcept {
        return vertex_program && description_.vertex_projects ? projection_prefix_ : projected_mask_;
    }
};
inline std::shared_ptr<const FixedPixelProgram> CreateFixedPixelProgram(FixedPixelDescription description){return std::make_shared<const FixedPixelProgram>(description);}
} // namespace gpu
