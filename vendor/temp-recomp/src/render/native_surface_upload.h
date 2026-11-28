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
// Carried forward from the projectâ€™s bundled runtime/gpu/surface_upload.h.
#pragma once
#include "native_image.h"
#include <cstring>
namespace gpu {
struct Surface;
// Optional source/asset boundary, called on the rendering owner thread with the
// recorder's immutable Surface. A returned view and reader stay valid through
// immediate CPU consumption. Pixel storage must obey existing resource fences.
// true+empty means a known surface with no colour upload (e.g. depth).
// false means unsupported and retains the original source upload path.
class SurfaceUploadSource {
public:
    virtual ~SurfaceUploadSource()=default;
    virtual bool Capture(const Surface&,ImageView&pixels)=0;
};
inline bool UseNativeSurfaceUploads(const char*value){return !value || !std::strcmp(value,"1");}
} // namespace gpu
