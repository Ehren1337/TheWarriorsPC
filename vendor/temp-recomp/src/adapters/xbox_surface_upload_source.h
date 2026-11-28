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
// Carried forward from the project's bundled runtime/xdk/surface_upload_source.h.
#pragma once
#include "../render/native_surface_upload.h"
#include "../render/native_graphics_state.h"
#include "xbox_image_source.h"
namespace xdk {
class NativeSurfaceUploadSource final:public gpu::SurfaceUploadSource {
    NativeImageSource images_;
public:
    bool Capture(const gpu::Surface&s,gpu::ImageView&pixels)override{
        pixels={};if(!s.header)return false;
        auto image=images_.Capture(s.header);if(!gpu::ImageBound(image))return false;
        if(image.description.shadow)return true;
        // Preserve uncommon compressed/float/cube/volume source behavior on
        // the reference path until that target upload has its own proof.
        const auto&d=image.description;
        if(d.format!=gpu::ImageFormat::Bgra8 || d.depth!=1 || (d.flags&gpu::ImageCube))return false;
        pixels=image;return true;
    }
};
} // namespace xdk
