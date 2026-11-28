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

#include <atomic>
#include <cstdint>

namespace app {

// The PC host reports the aspect mode currently exposed to Xbox software.
bool Widescreen();

}  // namespace app

namespace kernel {

uint32_t SavedDataAddress();
void SetSavedDataAddress(uint32_t surface);

// The refresh service publishes Xbox field phase independently of the mutable
// library blank counters and the host monitor's physical scanout.
inline std::atomic<bool> native_display_field{false};
inline void PublishNativeDisplayField(bool field) {
    native_display_field.store(field, std::memory_order_release);
}
inline uint32_t NativeDisplayField() {
    return native_display_field.load(std::memory_order_acquire) ? 1u : 0u;
}

}  // namespace kernel
