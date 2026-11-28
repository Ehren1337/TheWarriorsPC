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
// Carried forward from the bundled Xbox kernel compatibility implementation.
#include "console_rc4.h"

#include <stdexcept>
#include <utility>

namespace crypto {

void Rc4Key(void* state, const uint8_t* key, std::size_t length) {
    if (length == 0) throw std::invalid_argument("Xbox RC4 key length is zero");
    auto* permutation = static_cast<uint8_t*>(state);
    for (unsigned i = 0; i < 256; ++i) permutation[i] = static_cast<uint8_t>(i);

    std::size_t key_index = 0;
    uint8_t j = 0;
    for (unsigned i = 0; i < 256; ++i) {
        j = static_cast<uint8_t>(j + permutation[i] + key[key_index]);
        std::swap(permutation[i], permutation[j]);
        // Cycle through the key in its original order without division.
        if (++key_index == length) key_index = 0;
    }
    permutation[256] = 0;
    permutation[257] = 0;
}

void Rc4Crypt(void* state, uint8_t* data, std::size_t length) {
    auto* permutation = static_cast<uint8_t*>(state);
    uint8_t i = permutation[256], j = permutation[257];
    for (std::size_t n = 0; n < length; ++n) {
        ++i;
        j = static_cast<uint8_t>(j + permutation[i]);
        std::swap(permutation[i], permutation[j]);
        data[n] ^= permutation[static_cast<uint8_t>(permutation[i] + permutation[j])];
    }
    permutation[256] = i;
    permutation[257] = j;
}

}  // namespace crypto
