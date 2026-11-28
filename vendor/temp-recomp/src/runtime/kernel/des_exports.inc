// DES permutations and substitution boxes are from FIPS 46-3.
// This SDK representation is shared by XcKeyTable and XcBlockCryptCBC.
// The guest owns the table. Each DES schedule occupies 128 bytes.
// The guest can copy it without any host-owned state.

namespace {

using DesSchedule = std::array<uint64_t, 16>;
static_assert(sizeof(DesSchedule) == 128);
constexpr size_t kDesBlockBytes = 8;

constexpr uint8_t kDesKeyOrder[] = {
    57, 49, 41, 33, 25, 17,  9,  1, 58, 50, 42, 34, 26, 18,
    10,  2, 59, 51, 43, 35, 27, 19, 11,  3, 60, 52, 44, 36,
    63, 55, 47, 39, 31, 23, 15,  7, 62, 54, 46, 38, 30, 22,
    14,  6, 61, 53, 45, 37, 29, 21, 13,  5, 28, 20, 12,  4,
};
constexpr uint8_t kDesRoundOrder[] = {
    14, 17, 11, 24,  1,  5,  3, 28, 15,  6, 21, 10,
    23, 19, 12,  4, 26,  8, 16,  7, 27, 20, 13,  2,
    41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48,
    44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32,
};
constexpr uint8_t kDesRoundRotations[] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};
constexpr uint8_t kDesInitialOrder[] = {
    58, 50, 42, 34, 26, 18, 10,  2, 60, 52, 44, 36, 28, 20, 12,  4,
    62, 54, 46, 38, 30, 22, 14,  6, 64, 56, 48, 40, 32, 24, 16,  8,
    57, 49, 41, 33, 25, 17,  9,  1, 59, 51, 43, 35, 27, 19, 11,  3,
    61, 53, 45, 37, 29, 21, 13,  5, 63, 55, 47, 39, 31, 23, 15,  7,
};
constexpr uint8_t kDesFinalOrder[] = {
    40,  8, 48, 16, 56, 24, 64, 32, 39,  7, 47, 15, 55, 23, 63, 31,
    38,  6, 46, 14, 54, 22, 62, 30, 37,  5, 45, 13, 53, 21, 61, 29,
    36,  4, 44, 12, 52, 20, 60, 28, 35,  3, 43, 11, 51, 19, 59, 27,
    34,  2, 42, 10, 50, 18, 58, 26, 33,  1, 41,  9, 49, 17, 57, 25,
};
constexpr uint8_t kDesExpansion[] = {
    32,  1,  2,  3,  4,  5,  4,  5,  6,  7,  8,  9,
     8,  9, 10, 11, 12, 13, 12, 13, 14, 15, 16, 17,
    16, 17, 18, 19, 20, 21, 20, 21, 22, 23, 24, 25,
    24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32,  1,
};
constexpr uint8_t kDesPermutation[] = {
    16,  7, 20, 21, 29, 12, 28, 17,  1, 15, 23, 26,  5, 18, 31, 10,
     2,  8, 24, 14, 32, 27,  3,  9, 19, 13, 30,  6, 22, 11,  4, 25,
};
constexpr uint8_t kDesSBoxes[8][64] = {
    {
        14,  4, 13,  1,  2, 15, 11,  8,  3, 10,  6, 12,  5,  9,  0,  7,
         0, 15,  7,  4, 14,  2, 13,  1, 10,  6, 12, 11,  9,  5,  3,  8,
         4,  1, 14,  8, 13,  6,  2, 11, 15, 12,  9,  7,  3, 10,  5,  0,
        15, 12,  8,  2,  4,  9,  1,  7,  5, 11,  3, 14, 10,  0,  6, 13,
    }, {
        15,  1,  8, 14,  6, 11,  3,  4,  9,  7,  2, 13, 12,  0,  5, 10,
         3, 13,  4,  7, 15,  2,  8, 14, 12,  0,  1, 10,  6,  9, 11,  5,
         0, 14,  7, 11, 10,  4, 13,  1,  5,  8, 12,  6,  9,  3,  2, 15,
        13,  8, 10,  1,  3, 15,  4,  2, 11,  6,  7, 12,  0,  5, 14,  9,
    }, {
        10,  0,  9, 14,  6,  3, 15,  5,  1, 13, 12,  7, 11,  4,  2,  8,
        13,  7,  0,  9,  3,  4,  6, 10,  2,  8,  5, 14, 12, 11, 15,  1,
        13,  6,  4,  9,  8, 15,  3,  0, 11,  1,  2, 12,  5, 10, 14,  7,
         1, 10, 13,  0,  6,  9,  8,  7,  4, 15, 14,  3, 11,  5,  2, 12,
    }, {
         7, 13, 14,  3,  0,  6,  9, 10,  1,  2,  8,  5, 11, 12,  4, 15,
        13,  8, 11,  5,  6, 15,  0,  3,  4,  7,  2, 12,  1, 10, 14,  9,
        10,  6,  9,  0, 12, 11,  7, 13, 15,  1,  3, 14,  5,  2,  8,  4,
         3, 15,  0,  6, 10,  1, 13,  8,  9,  4,  5, 11, 12,  7,  2, 14,
    }, {
         2, 12,  4,  1,  7, 10, 11,  6,  8,  5,  3, 15, 13,  0, 14,  9,
        14, 11,  2, 12,  4,  7, 13,  1,  5,  0, 15, 10,  3,  9,  8,  6,
         4,  2,  1, 11, 10, 13,  7,  8, 15,  9, 12,  5,  6,  3,  0, 14,
        11,  8, 12,  7,  1, 14,  2, 13,  6, 15,  0,  9, 10,  4,  5,  3,
    }, {
        12,  1, 10, 15,  9,  2,  6,  8,  0, 13,  3,  4, 14,  7,  5, 11,
        10, 15,  4,  2,  7, 12,  9,  5,  6,  1, 13, 14,  0, 11,  3,  8,
         9, 14, 15,  5,  2,  8, 12,  3,  7,  0,  4, 10,  1, 13, 11,  6,
         4,  3,  2, 12,  9,  5, 15, 10, 11, 14,  1,  7,  6,  0,  8, 13,
    }, {
         4, 11,  2, 14, 15,  0,  8, 13,  3, 12,  9,  7,  5, 10,  6,  1,
        13,  0, 11,  7,  4,  9,  1, 10, 14,  3,  5, 12,  2, 15,  8,  6,
         1,  4, 11, 13, 12,  3,  7, 14, 10, 15,  6,  8,  0,  5,  9,  2,
         6, 11, 13,  8,  1,  4, 10,  7,  9,  5,  0, 15, 14,  2,  3, 12,
    }, {
        13,  2,  8,  4,  6, 15, 11,  1, 10,  9,  3, 14,  5,  0, 12,  7,
         1, 15, 13,  8, 10,  3,  7,  4, 12,  5,  6, 11,  0, 14,  9,  2,
         7, 11,  4,  1,  9, 12, 14,  2,  0,  6, 10, 13, 15,  3,  5,  8,
         2,  1, 14,  7,  4, 10,  8, 13, 15, 12,  9,  0,  3,  5,  6, 11,
    },
};

template<unsigned InputBits, size_t Count>
constexpr uint64_t DesPermute(uint64_t value, const uint8_t (&order)[Count]) {
    uint64_t output = 0;
    for (unsigned bit : order) output = (output << 1) | ((value >> (InputBits - bit)) & 1u);
    return output;
}

constexpr auto kDesSubstitution = [] {
    std::array<std::array<uint32_t, 64>, 8> tables{};
    for (unsigned box = 0; box < tables.size(); ++box) {
        for (unsigned chunk = 0; chunk < tables[box].size(); ++chunk) {
            const unsigned row = ((chunk & 0x20u) >> 4) | (chunk & 1u);
            const unsigned column = (chunk >> 1) & 15u;
            const uint32_t substitution = uint32_t(kDesSBoxes[box][16 * row + column]) << (28 - 4 * box);
            tables[box][chunk] = uint32_t(DesPermute<32>(substitution, kDesPermutation));
        }
    }
    return tables;
}();

uint64_t ReadDesBlock(const uint8_t* bytes) {
    uint64_t value = 0;
    for (size_t i = 0; i < kDesBlockBytes; ++i) value = (value << 8) | bytes[i];
    return value;
}

void WriteDesBlock(uint8_t* bytes, uint64_t value) {
    for (size_t i = kDesBlockBytes; i-- != 0;) {
        bytes[i] = uint8_t(value);
        value >>= 8;
    }
}

DesSchedule BuildDesSchedule(const uint8_t* key) {
    constexpr uint32_t half_mask = (1u << 28) - 1;
    const uint64_t selected = DesPermute<64>(ReadDesBlock(key), kDesKeyOrder);
    uint32_t left = uint32_t(selected >> 28);
    uint32_t right = uint32_t(selected) & half_mask;
    DesSchedule schedule;
    for (size_t round = 0; round < schedule.size(); ++round) {
        const unsigned shift = kDesRoundRotations[round];
        left = ((left << shift) | (left >> (28 - shift))) & half_mask;
        right = ((right << shift) | (right >> (28 - shift))) & half_mask;
        schedule[round] = DesPermute<56>((uint64_t(left) << 28) | right, kDesRoundOrder);
    }
    return schedule;
}

// The final permutation of one DES stage cancels the initial permutation of
// the next stage in Triple DES, so this returns the pre-permutation result.
uint64_t ApplyDesRounds(uint64_t block, const DesSchedule& key, bool encrypt) {
    uint32_t left = uint32_t(block >> 32);
    uint32_t right = uint32_t(block);
    for (size_t round = 0; round < key.size(); ++round) {
        const uint64_t expanded = DesPermute<32>(right, kDesExpansion) ^ key[encrypt ? round : key.size() - 1 - round];
        uint32_t mixed = 0;
        for (unsigned box = 0; box < kDesSubstitution.size(); ++box)
            mixed |= kDesSubstitution[box][(expanded >> (42 - 6 * box)) & 63u];
        const uint32_t next = left ^ mixed;
        left = right;
        right = next;
    }
    return (uint64_t(right) << 32) | left;
}

uint64_t CryptDesBlock(uint64_t value, const std::array<DesSchedule, 3>& keys, bool triple, bool encrypt) {
    value = DesPermute<64>(value, kDesInitialOrder);
    value = ApplyDesRounds(value, keys[!encrypt && triple ? 2 : 0], encrypt);
    if (triple) {
        value = ApplyDesRounds(value, keys[1], !encrypt);
        value = ApplyDesRounds(value, keys[encrypt ? 2 : 0], encrypt);
    }
    return DesPermute<64>(value, kDesFinalOrder);
}

uint8_t* RequireDesBuffer(X86Context& ctx, uint32_t address, uint32_t bytes, bool writable) {
    if (auto* buffer = FindCryptoGuestBuffer(address, bytes, writable)) return buffer;
    x86_trap(ctx, R32(ctx.esp), "Inaccessible DES buffer");
}

}  // namespace

KERNEL_EXPORT(346, XcDESKeyParity, 2) {
    const uint32_t length = a[1];
    if (!length) return 0;

    const mem::BackingLease backing;
    auto* key = RequireDesBuffer(ctx, a[0], length, true);
    const auto writing = temp_recomp::AdmitHostWrite(key, length);
    // The least significant bit carries odd parity in each DES key byte.
    for (uint32_t i = 0; i < length; ++i)
        key[i] ^= uint8_t((std::popcount(key[i]) & 1u) ^ 1u);
    return 0;
}

KERNEL_EXPORT(347, XcKeyTable, 3) {
    const size_t schedules = a[0] ? 3u : 1u;
    const uint32_t table_bytes = uint32_t(schedules * sizeof(DesSchedule));
    const mem::BackingLease backing;
    const auto* key = RequireDesBuffer(ctx, a[2], uint32_t(schedules * kDesBlockBytes), false);
    auto* table = RequireDesBuffer(ctx, a[1], table_bytes, true);

    std::array<DesSchedule, 3> keys;
    for (size_t i = 0; i < schedules; ++i) keys[i] = BuildDesSchedule(key + i * kDesBlockBytes);
    const auto writing = temp_recomp::AdmitHostWrite(table, table_bytes);
    std::memcpy(table, keys.data(), table_bytes);
    return 0;
}

KERNEL_EXPORT(349, XcBlockCryptCBC, 7) {
    const uint32_t length = a[1];
    if (!length) return 0;
    if (length % kDesBlockBytes) x86_trap(ctx, R32(ctx.esp), "Invalid DES CBC length");

    const bool triple = a[0] != 0;
    const bool encrypt = a[5] != 0;
    const uint32_t table_bytes = uint32_t((triple ? 3u : 1u) * sizeof(DesSchedule));

    const mem::BackingLease backing;
    const uint32_t output_address = a[2], input_address = a[3];
    auto* output = RequireDesBuffer(ctx, output_address, length, true);
    const auto* input = RequireDesBuffer(ctx, input_address, length, false);
    const auto* table = RequireDesBuffer(ctx, a[4], table_bytes, false);
    auto* feedback = RequireDesBuffer(ctx, a[6], kDesBlockBytes, true);

    std::array<DesSchedule, 3> keys;
    std::memcpy(keys.data(), table, table_bytes);
    uint64_t chain = ReadDesBlock(feedback);
    {
        const auto writing = temp_recomp::AdmitHostWrite(output, length);
        // Forward overlap can overwrite unread data. Exact in-place calls
        // and destinations at lower addresses need no preliminary copy.
        if (output_address > input_address && output_address - input_address < length) {
            std::memmove(output, input, length);
            input = output;
        }
        for (size_t offset = 0; offset < length; offset += kDesBlockBytes) {
            const uint64_t block = ReadDesBlock(input + offset);
            const uint64_t result = encrypt
                ? CryptDesBlock(block ^ chain, keys, triple, true)
                : CryptDesBlock(block, keys, triple, false) ^ chain;
            WriteDesBlock(output + offset, result);
            chain = encrypt ? result : block;
        }
    }
    const auto writing = temp_recomp::AdmitHostWrite(feedback, kDesBlockBytes);
    WriteDesBlock(feedback, chain);
    return 0;
}

