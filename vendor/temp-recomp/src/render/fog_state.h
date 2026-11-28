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
#include <cstdint>
namespace gpu {
// Native coefficient curves are distinct from the lossless Xbox API table mode.
enum class FogEquation:uint8_t { ApiParameters,Linear,Exponential,ExponentialSquared,AbsoluteLinear,AbsoluteExponential,AbsoluteExponentialSquared };
enum class FogInput:uint8_t { SpecularAlpha,RadialDistance,PlanarDepth,AbsolutePlanarDepth,Attribute };
// Only the implicit final blend uses this override; explicit pixel programs keep
// their selected final expression. Inherit preserves the prior native API path.
enum class FogFinal:uint8_t { Inherit,Diffuse,DiffuseSpecular,FogDiffuse,FogDiffuseSpecular };
} // namespace gpu
