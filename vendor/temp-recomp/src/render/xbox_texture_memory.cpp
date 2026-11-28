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
// Xbox format and image revision support carried forward from runtime/gpu/texture.cpp.
#include "xbox_texture_memory.h"
#include "dirty_image_epochs.h"
#include "xbox_texture_codec.h"

#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace gpu {

namespace {

temp_recomp::DirtyImageEpochs g_dirty;

}  // namespace

const FormatInfo& Format(uint32_t format) {
    return temp_recomp::xbox_texture::Format(format);
}

uint32_t LevelSize(const TextureDesc& d, uint32_t level) {
    return temp_recomp::xbox_texture::LevelSize(d, level);
}

uint32_t LevelOffset(const TextureDesc& d, uint32_t level) {
    return temp_recomp::xbox_texture::LevelOffset(d, level);
}

uint32_t FaceSize(const TextureDesc& d) { return temp_recomp::xbox_texture::FaceSize(d); }
uint32_t TotalSize(const TextureDesc& d) { return temp_recomp::xbox_texture::TotalSize(d); }

bool BorrowTextureLevel(const TextureDesc& d, uint32_t level, uint32_t face,
                        std::span<const uint8_t> bytes, temp_recomp::ImageRows& out) {
    return temp_recomp::xbox_texture::BorrowTextureLevel(d, level, face, bytes, out);
}

void DecodeLevel(const TextureDesc& d, uint32_t level, uint32_t face, const uint8_t* guest,
                 const uint32_t* palette, std::vector<uint8_t>& out, uint32_t& row_pitch) {
    temp_recomp::xbox_texture::DecodeLevel(d, level, face, guest, palette, out, row_pitch);
}

uint32_t LinearColorFormat(uint32_t format) { return temp_recomp::xbox_texture::LinearColorFormat(format); }
uint32_t LinearDepthFormat(uint32_t format) { return temp_recomp::xbox_texture::LinearDepthFormat(format); }

void MarkDirtyData(uint32_t data) {
    g_dirty.Mark(data);
}

uint64_t DirtyEpoch(uint32_t data) {
    static const bool indexed = [] {
        const char* value = std::getenv("TEMP_RECOMP_DIRTY_IMAGE_INDEX");
        if (!value || !std::strcmp(value, "1")) return true;
        if (!std::strcmp(value, "0")) return false;
        throw std::invalid_argument("TEMP_RECOMP_DIRTY_IMAGE_INDEX must be 0 or 1");
    }();
    return indexed ? g_dirty.Read(data) : g_dirty.ReadExact(data);
}

}  // namespace gpu
