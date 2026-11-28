// Adapted from the project's XboxXBERecomp renderer.
// SPDX-License-Identifier: MIT
//
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <utility>

namespace temp_recomp {

// Allocate the sampled copy before changing the source or recording commands.
// The caller owns resource transitions and keeps the copy alive through use.
inline HRESULT CreateD3D12FeedbackCopy(ID3D12Device& device, ID3D12Resource& source,
    Microsoft::WRL::ComPtr<ID3D12Resource>& output, D3D12_RESOURCE_STATES& state) noexcept {
    if (output) return E_INVALIDARG;
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    auto desc = source.GetDesc();
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    Microsoft::WRL::ComPtr<ID3D12Resource> copy;
    const auto status = device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
        &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&copy));
    if (FAILED(status)) return status;
    if (!copy) return E_UNEXPECTED;
    output = std::move(copy);
    state = D3D12_RESOURCE_STATE_COPY_DEST;
    return S_OK;
}

}  // namespace temp_recomp
