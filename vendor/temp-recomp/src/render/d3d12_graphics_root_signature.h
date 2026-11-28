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

// Root bindings used by the generated Xbox graphics shaders and utility draws.
// Publish an owning handle only after the actual device creates the signature.
inline HRESULT CreateD3D12GraphicsRootSignature(ID3D12Device* device,
    Microsoft::WRL::ComPtr<ID3D12RootSignature>& output) {
    if (!device) return E_POINTER;

    D3D12_DESCRIPTOR_RANGE ranges[2] = {
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 4},
        {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 4},
    };
    D3D12_ROOT_PARAMETER parameters[6]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[1].Descriptor.ShaderRegister = 1;
    for (unsigned i = 0; i < 2; ++i) {
        parameters[2 + i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[2 + i].DescriptorTable = {1, &ranges[i]};
        parameters[2 + i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }
    parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    parameters[4].Descriptor.ShaderRegister = 4;
    parameters[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    parameters[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[5].Descriptor.ShaderRegister = 2;
    parameters[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
    const D3D12_ROOT_SIGNATURE_DESC description{6, parameters, 0, nullptr,
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};

    Microsoft::WRL::ComPtr<ID3DBlob> serialized;
    auto status = D3D12SerializeRootSignature(&description, D3D_ROOT_SIGNATURE_VERSION_1,
                                             &serialized, nullptr);
    if (FAILED(status)) return status;
    if (!serialized) return E_UNEXPECTED;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> signature;
    status = device->CreateRootSignature(0, serialized->GetBufferPointer(),
                                         serialized->GetBufferSize(), IID_PPV_ARGS(&signature));
    if (FAILED(status)) return status;
    if (!signature) return E_UNEXPECTED;
    output = std::move(signature);
    return status;
}

}  // namespace temp_recomp
