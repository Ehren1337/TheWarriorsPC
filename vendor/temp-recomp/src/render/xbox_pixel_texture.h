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
// Native texture-stage operations. Source bit fields belong in the XDK adapter.
#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <stdexcept>
namespace gpu {
enum class PixelTextureOp:uint8_t { Zero,Project2D,Project3D,Cube,PassThrough,ClipPlane,Bump,BumpLuminance,Dot2D,DotDepth,ReflectDiffuse,ReflectSpecular,Dot3D,DotCube,DependentAR,DependentGB,DotProduct,Unsupported,ReflectConstantEye };
enum class PixelDotMapping:uint8_t { Unsigned,Offset128,ComplementNormalized,Complement };
enum class PixelClipSign:uint8_t { LessThanZero,AtLeastZero };
enum class PixelConstantSource:uint8_t { Input0,Input1,Input2,Input3,Input4,Input5,Input6,Input7,Literal };
struct PixelConstantBindings {
    std::array<PixelConstantSource,8> c0,c1;
    PixelConstantSource final0=PixelConstantSource::Literal,final1=PixelConstantSource::Literal;
    PixelConstantBindings(){c0.fill(PixelConstantSource::Literal);c1.fill(PixelConstantSource::Literal);}
};
struct PixelTextureRoute {
    PixelDotMapping mapping=PixelDotMapping::Unsigned;
    uint8_t input_stage=0;
    std::array<PixelClipSign,4> clip{};
};
struct PixelTextureRouting { std::array<PixelTextureRoute,4> stages{}; };
struct PixelTextureModes {
    std::array<PixelTextureOp,4> operations{};
    bool operator==(const PixelTextureModes&)const=default;
};
inline constexpr uint32_t PixelTextureModeBytes(const PixelTextureModes& modes) noexcept {
    if constexpr (std::endian::native == std::endian::little) {
        return std::bit_cast<uint32_t>(modes.operations);
    } else {
        const auto& operation = modes.operations;
        return uint32_t(operation[0]) | (uint32_t(operation[1]) << 8) |
            (uint32_t(operation[2]) << 16) | (uint32_t(operation[3]) << 24);
    }
}

// Each byte gets a bias of 127 minus its allowed maximum. If the input
// high bits are clear, the sums stay below 255, so no carry crosses a byte.
inline constexpr bool PixelTextureModeBytesFit(uint32_t bytes, uint32_t bias) noexcept {
    return ((bytes | (bytes + bias)) & 0x80808080u) == 0;
}

inline bool ValidPixelTextureModes(const PixelTextureModes& modes) noexcept {
    constexpr uint32_t last = uint32_t(PixelTextureOp::ReflectConstantEye);
    static_assert(last > 0 && last < 128);
    constexpr uint32_t bias = (128 - last) * 0x00010101u | ((127 - last) << 24);
    return PixelTextureModeBytesFit(PixelTextureModeBytes(modes), bias);
}

inline bool PixelTextureSamples(PixelTextureOp op)noexcept{
    return op!=PixelTextureOp::Zero&&op!=PixelTextureOp::PassThrough&&op!=PixelTextureOp::ClipPlane&&op!=PixelTextureOp::DotDepth&&op!=PixelTextureOp::DotProduct;
}
inline PixelTextureOp ResolvePixelTextureOp(PixelTextureOp op,bool image,bool cube,bool volume_or_shadow){
    if(op>PixelTextureOp::ReflectConstantEye)throw std::invalid_argument("Invalid native pixel texture operation");
    if(!image&&op!=PixelTextureOp::PassThrough&&op!=PixelTextureOp::ClipPlane&&op!=PixelTextureOp::DotDepth&&op!=PixelTextureOp::DotProduct)return PixelTextureOp::Zero;
    if(op==PixelTextureOp::Project2D||op==PixelTextureOp::Project3D||op==PixelTextureOp::Cube)return cube?PixelTextureOp::Cube:volume_or_shadow?PixelTextureOp::Project3D:PixelTextureOp::Project2D;
    if(op==PixelTextureOp::Dot3D||op==PixelTextureOp::DotCube)return cube?PixelTextureOp::DotCube:PixelTextureOp::Dot3D;
    return op;
}
} // namespace gpu
