// Moved from the bundled runtime. See console_sha1.cpp for its MIT notice.
#pragma once
#include <cstddef>
#include <cstdint>

namespace crypto {

// The caller owns the console's SHA context buffer.
void ShaInit(void* ctx);
void ShaUpdate(void* ctx, const uint8_t* data, size_t len);
void ShaFinal(void* ctx, uint8_t digest[20]);
void Hmac(const uint8_t* key, size_t key_len, const uint8_t* a, size_t a_len,
          const uint8_t* b, size_t b_len, uint8_t digest[20]);

}  // namespace crypto
