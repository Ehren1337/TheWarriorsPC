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
// Carried forward from the project's bundled runtime/gpu/retained_gpu_target.h.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

namespace gpu {

struct RetainedGpuTarget final : temp_recomp::RetainedRenderTarget {
    bool HasNewerGpuContents() const noexcept override { return gpu_written; }

    RetainedGpuTarget() = default;
    RetainedGpuTarget(const RetainedGpuTarget&) = delete;
    RetainedGpuTarget& operator=(const RetainedGpuTarget&) = delete;
    RetainedGpuTarget(RetainedGpuTarget&&) noexcept = default;
    RetainedGpuTarget& operator=(RetainedGpuTarget&&) noexcept = default;

    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    uint64_t allocation = 0;
    uint32_t data = 0, source_format = 0, source_size = 0, guest_width = 0, guest_height = 0;
    uint32_t width = 0, height = 0, bytes = 0;
    float x_offset = 0;
    bool depth = false, gpu_written = false;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    uint64_t epoch = 0, signature = 0;
    std::vector<uint8_t> previous_read;
};

} // namespace gpu
