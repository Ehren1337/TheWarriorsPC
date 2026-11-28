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
// Renderer lifetime and shader gating carried forward from runtime/xdk/d3d8.cpp.
#pragma once

#include "native_graphics_backend.h"

#include <mutex>
#include <utility>

namespace temp_recomp {

// The producer serializes Ensure, Backend, and Retire. The shader gate also
// serializes hints and process shutdown with publication and retirement.
class NativeGraphicsDevice {
public:
    const std::unique_ptr<gpu::Backend>& Backend() const noexcept { return backend_; }

    template<class Create, class Wrap>
    bool Ensure(uint32_t width, uint32_t height, Create&& create, Wrap&& wrap) {
        if (backend_) return true;
        std::unique_ptr<gpu::Backend> backend = std::forward<Create>(create)();
        if (!backend || !backend->Init(width, height)) return false;
        backend = std::forward<Wrap>(wrap)(std::move(backend));
        if (!backend) return false;

        std::lock_guard lock(shader_gate_);
        backend_ = std::move(backend);
        // Queued draws can request preparation before the first API hint.
        if (shader_stopping_)
            backend_->StopShaderPreparation();
        else
            shader_published_ = true;
        return true;
    }

    void PrepareVertexShader(const gpu::VertexShader& shader) {
        std::lock_guard lock(shader_gate_);
        if (!shader_stopping_ && shader_published_)
            backend_->PrepareVertexShader(shader);
    }

    // During process shutdown every later backend starts with hints stopped.
    void StopShaderPreparation() {
        std::lock_guard lock(shader_gate_);
        shader_stopping_ = true;
        if (shader_published_) backend_->StopShaderPreparation();
    }

    // Device recreation retires just the current backend. Unpublish under the
    // same gate before destroying queue and D3D resources.
    void Retire() {
        {
            std::lock_guard lock(shader_gate_);
            if (std::exchange(shader_published_, false))
                backend_->StopShaderPreparation();
        }
        backend_.reset();
    }

private:
    std::mutex shader_gate_;
    bool shader_stopping_ = false;
    bool shader_published_ = false;
    std::unique_ptr<gpu::Backend> backend_;
};

} // namespace temp_recomp

