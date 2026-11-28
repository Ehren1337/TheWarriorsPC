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
// Carried forward from runtime/xdk/gpu_callback_service.h.
#pragma once

#include "native_completion.h"

#include <span>
#include <utility>

namespace gpu { class Backend; }

namespace temp_recomp {

struct CompletionDelivery {
    gpu::Backend* backend = nullptr;
    CompletionMarker marker;
    std::span<const uint8_t> gamma;
    bool source_presentation = false;
};

inline thread_local const CompletionDelivery* current_completion_delivery = nullptr;

inline const CompletionDelivery* CurrentCompletionDelivery() {
    return current_completion_delivery;
}

class CompletionDeliveryScope {
    CompletionDelivery delivery_;

public:
    CompletionDeliveryScope(gpu::Backend& backend, CompletionMarker marker,
                            std::span<const uint8_t> gamma = {}, bool source = false)
        : delivery_{&backend, std::move(marker), gamma, source} {
        delivery_.marker.Validate();
        if (current_completion_delivery) throw std::logic_error("Nested native callback delivery scope");
        current_completion_delivery = &delivery_;
    }
    ~CompletionDeliveryScope() { current_completion_delivery = nullptr; }
    CompletionDeliveryScope(const CompletionDeliveryScope&) = delete;
    CompletionDeliveryScope& operator=(const CompletionDeliveryScope&) = delete;
};

} // namespace temp_recomp

