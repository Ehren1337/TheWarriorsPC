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

enum class ImageFormat:uint8_t { Bgra8,BC1,BC2,BC3,R32Float,R16Unorm,Unknown };
inline constexpr uint8_t kF24ShadowDepth = 3;
enum ImageFlags:uint8_t { ImageCube=1,ImageRectCoordinates=2,ImagePalette=4 };
struct ImageDescription {
    uint32_t width=1,height=1,depth=1,levels=1;
    ImageFormat format=ImageFormat::Unknown;
    uint8_t flags=0,shadow=0,reserved=0;
    bool operator==(const ImageDescription&)const=default;
};

} // namespace gpu
