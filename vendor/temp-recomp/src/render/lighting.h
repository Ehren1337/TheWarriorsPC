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
#include <type_traits>
namespace gpu {
enum class LightType : uint32_t { Disabled, Point, Spot, Directional };
struct Material {
    std::array<float,4> diffuse{}, ambient{}, specular{}, emissive{};
    float power = 0;
};
struct Light {
    LightType type = LightType::Disabled;
    std::array<float,4> diffuse{}, specular{}, ambient{};
    std::array<float,3> position{}, direction{};
    float range=0, falloff=0;
    std::array<float,3> attenuation{};
    float theta=0, phi=0;
};
enum class MaterialSource : uint32_t { Material, Diffuse, Specular, MaterialFallback };
enum class TextureGeneration : uint32_t { None, CameraNormal, CameraPosition, CameraReflection, Mode4, Mode5, Mode6, Mode7 };
struct TextureCoordinates {
    uint32_t set=0;
    TextureGeneration generation=TextureGeneration::None;
    uint32_t transform_components=0, projected=0, input_components=2;
};
struct FixedVertexControls {
    uint32_t lighting=0, specular=0, local_viewer=0, normalize_normals=0;
    MaterialSource diffuse=MaterialSource::Material, specular_material=MaterialSource::Material;
    MaterialSource ambient_material=MaterialSource::Material, emissive=MaterialSource::Material;
    std::array<float,4> ambient{};
    std::array<TextureCoordinates,4> texture{};
    uint32_t vertex_blend=0;  // D3DVERTEXBLENDFLAGS (FixedVertexBlend), 0 off
};
static_assert(std::is_trivially_copyable_v<Material> && std::is_standard_layout_v<Material> && sizeof(Material)==68);
static_assert(offsetof(Material,power)==64);
static_assert(std::is_trivially_copyable_v<Light> && std::is_standard_layout_v<Light> && sizeof(Light)==104);
static_assert(offsetof(Light,diffuse)==4 && offsetof(Light,specular)==20 && offsetof(Light,ambient)==36);
static_assert(offsetof(Light,position)==52 && offsetof(Light,direction)==64 && offsetof(Light,range)==76);
static_assert(offsetof(Light,falloff)==80 && offsetof(Light,attenuation)==84 && offsetof(Light,theta)==96 && offsetof(Light,phi)==100);
static_assert(std::is_trivially_copyable_v<FixedVertexControls> && sizeof(FixedVertexControls)==132);
} // namespace gpu
