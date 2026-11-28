// Xbox RSA1 describes a little-endian public modulus and signature. Snapshot
// guest input before passing the corresponding big-endian data to Windows.

KERNEL_EXPORT(344, XcVerifyPKCS1Signature, 3) {
    constexpr uint32_t key_header_bytes = 20;
    constexpr uint32_t max_modulus_bytes = 512;
    constexpr uint32_t rsa1_magic = 0x31415352u;

    std::array<uint8_t, sizeof(BCRYPT_RSAKEY_BLOB) + 4 + max_modulus_bytes> key_blob{};
    std::array<uint8_t, max_modulus_bytes> signature{};
    std::array<uint8_t, 20> digest{};
    uint32_t modulus_bytes;
    uint32_t blob_bytes;
    {
        const mem::BackingLease backing;
        const auto* bytes = FindCryptoGuestBuffer(a[1], key_header_bytes, false);
        if (!bytes) return 0;
        std::array<uint32_t, 5> key_header;
        std::memcpy(key_header.data(), bytes, key_header_bytes);

        const auto [magic, storage_bytes, bits, payload_bytes, exponent] = key_header;
        if (magic != rsa1_magic || bits < 512 || bits > 8 * max_modulus_bytes ||
            (bits % 8) != 0 || exponent < 3 || (exponent & 1) == 0)
            return 0;
        modulus_bytes = bits / 8;
        if (storage_bytes != modulus_bytes + 8 || payload_bytes != modulus_bytes - 1) return 0;
        const auto* key = FindCryptoGuestBuffer(a[1], key_header_bytes + modulus_bytes, false);
        const auto* sig = FindCryptoGuestBuffer(a[0], modulus_bytes, false);
        const auto* hash = FindCryptoGuestBuffer(a[2], uint32_t(digest.size()), false);
        if (!key || !sig || !hash) return 0;

        const uint32_t exponent_bytes = (std::bit_width(exponent) + 7) / 8;
        const BCRYPT_RSAKEY_BLOB header{BCRYPT_RSAPUBLIC_MAGIC, bits, exponent_bytes, modulus_bytes, 0, 0};
        std::memcpy(key_blob.data(), &header, sizeof(header));
        auto* data = key_blob.data() + sizeof(header);
        for (uint32_t i = 0; i < exponent_bytes; ++i)
            data[i] = uint8_t(exponent >> (8 * (exponent_bytes - i - 1)));
        std::reverse_copy(key + key_header_bytes, key + key_header_bytes + modulus_bytes, data + exponent_bytes);
        std::reverse_copy(sig, sig + modulus_bytes, signature.begin());
        std::memcpy(digest.data(), hash, digest.size());
        blob_bytes = uint32_t(sizeof(header)) + exponent_bytes + modulus_bytes;
    }

    BCRYPT_KEY_HANDLE key = nullptr;
    if (BCryptImportKeyPair(BCRYPT_RSA_ALG_HANDLE, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key,
                            key_blob.data(), blob_bytes, 0) != 0)
        return 0;

    // The signed retail XBEs use PKCS#1 padding around raw SHA-1. Also accept
    // the standard form with the SHA-1 DigestInfo through the same provider.
    BCRYPT_PKCS1_PADDING_INFO padding{nullptr};
    NTSTATUS status = BCryptVerifySignature(key, &padding, digest.data(), ULONG(digest.size()),
                                           signature.data(), modulus_bytes, BCRYPT_PAD_PKCS1);
    if (status != 0) {
        padding.pszAlgId = BCRYPT_SHA1_ALGORITHM;
        status = BCryptVerifySignature(key, &padding, digest.data(), ULONG(digest.size()),
                                       signature.data(), modulus_bytes, BCRYPT_PAD_PKCS1);
    }
    BCryptDestroyKey(key);
    return status == 0;
}

