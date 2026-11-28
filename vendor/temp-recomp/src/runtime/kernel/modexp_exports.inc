namespace {

using Words = std::span<const uint32_t>;
using MutableWords = std::span<uint32_t>;

Words SignificantWords(Words value) noexcept {
    while (!value.empty() && value.back() == 0) value = value.first(value.size() - 1);
    return value;
}

bool AtLeast(Words left, Words right) noexcept {
    for (size_t i = left.size(); i-- > 0;) {
        if (left[i] != right[i]) return left[i] > right[i];
    }
    return true;
}

void SubtractWords(MutableWords left, Words right) noexcept {
    uint64_t borrow = 0;
    for (size_t i = 0; i < left.size(); ++i) {
        const uint64_t difference = uint64_t(left[i]) - right[i] - borrow;
        left[i] = uint32_t(difference);
        borrow = difference >> 63;
    }
}

void DoubleAndAddBit(MutableWords value, bool bit, Words modulus) noexcept {
    uint64_t carry = bit;
    for (auto& word : value) {
        const uint64_t sum = uint64_t(word) * 2 + carry;
        word = uint32_t(sum);
        carry = sum >> 32;
    }
    if (carry || AtLeast(value, modulus)) SubtractWords(value, modulus);
}

void AddModulo(MutableWords value, Words more, Words modulus) noexcept {
    uint64_t carry = 0;
    for (size_t i = 0; i < value.size(); ++i) {
        const uint64_t sum = uint64_t(value[i]) + more[i] + carry;
        value[i] = uint32_t(sum);
        carry = sum >> 32;
    }
    if (carry || AtLeast(value, modulus)) SubtractWords(value, modulus);
}

template<class Visit>
void VisitBits(Words value, Visit&& visit) {
    value = SignificantWords(value);
    if (value.empty()) return;
    unsigned bits = std::bit_width(value.back());
    for (size_t i = value.size(); i-- > 0;) {
        for (unsigned bit = bits; bit-- > 0;) visit((value[i] >> bit) & 1u);
        bits = 32;
    }
}

// For odd moduli, hold operands in Montgomery form and reuse one product
// across exponent bits. The extra word keeps the final reduction carry.
void MontgomeryMultiply(Words left, Words right, Words modulus, uint32_t factor,
                        MutableWords product, MutableWords result) noexcept {
    const size_t width = modulus.size();
    std::fill(product.begin(), product.end(), 0u);
    for (size_t i = 0; i < width; ++i) {
        uint64_t carry = 0;
        for (size_t j = 0; j < width; ++j) {
            const uint64_t sum = uint64_t(left[i]) * right[j] + product[i + j] + carry;
            product[i + j] = uint32_t(sum);
            carry = sum >> 32;
        }
        product[i + width] = uint32_t(carry);
    }
    for (size_t i = 0; i < width; ++i) {
        const uint32_t digit = product[i] * factor;
        uint64_t carry = 0;
        for (size_t j = 0; j < width; ++j) {
            const uint64_t sum = uint64_t(digit) * modulus[j] + product[i + j] + carry;
            product[i + j] = uint32_t(sum);
            carry = sum >> 32;
        }
        for (size_t j = i + width; carry; ++j) {
            const uint64_t sum = uint64_t(product[j]) + carry;
            product[j] = uint32_t(sum);
            carry = sum >> 32;
        }
    }
    std::copy_n(product.begin() + width, width, result.begin());
    if (product.back() || AtLeast(result, modulus)) SubtractWords(result, modulus);
}

bool ComputeModExp(Words base, Words exponent, Words modulus, MutableWords result) {
    modulus = SignificantWords(modulus);
    if (modulus.empty()) return false;
    if (modulus.size() == 1 && modulus.front() == 1) {
        std::fill(result.begin(), result.end(), 0u);
        return true;
    }

    const size_t width = modulus.size();
    auto value = result.first(width);
    std::fill(result.begin(), result.end(), 0u);
    value.front() = 1;

    std::vector<uint32_t> base_remainder(width), temporary(width);
    VisitBits(base, [&](bool bit) { DoubleAndAddBit(base_remainder, bit, modulus); });

    const bool odd = modulus.front() & 1u;
    std::vector<uint32_t> product(odd ? width * 2 + 1 : 0);
    uint32_t inverse = 1;
    if (odd) {
        // Newton iteration modulo 2^32. Each step doubles the correct bits.
        for (unsigned i = 0; i < 5; ++i) inverse *= 2u - modulus.front() * inverse;
        // Convert residue x to x * 2^(32 * width) mod modulus.
        for (size_t i = 0; i < width * 32; ++i) {
            DoubleAndAddBit(base_remainder, false, modulus);
            DoubleAndAddBit(value, false, modulus);
        }
    }

    const auto multiply_into = [&](Words left, Words right) {
        if (odd) {
            MontgomeryMultiply(left, right, modulus, 0u - inverse, product, temporary);
        } else {
            // Even moduli have no inverse in the power-of-two radix.
            std::fill(temporary.begin(), temporary.end(), 0u);
            VisitBits(right, [&](bool bit) {
                DoubleAndAddBit(temporary, false, modulus);
                if (bit) AddModulo(temporary, left, modulus);
            });
        }
        std::copy(temporary.begin(), temporary.end(), value.begin());
    };
    VisitBits(exponent, [&](bool bit) {
        multiply_into(value, value);
        if (bit) multiply_into(value, base_remainder);
    });
    if (odd) {
        // Multiplication by an ordinary one removes the Montgomery factor.
        std::fill(base_remainder.begin(), base_remainder.end(), 0u);
        base_remainder.front() = 1;
        multiply_into(value, base_remainder);
    }
    return true;
}

bool AddressFitsWords(uint32_t address, uint64_t bytes) noexcept {
    return address != 0 && uint64_t(address) + bytes <= (uint64_t{1} << 32);
}

// Query guest protection while the allocator lease keeps access stable.
bool AllowsWords(uint32_t address, uint64_t bytes, bool write) {
    constexpr uint32_t read_only = 0x02;
    constexpr uint32_t read_write = 0x04;
    const uint64_t end = uint64_t(address) + bytes;
    for (uint64_t page = address; page < end; page = (page | (mem::kPage - 1u)) + 1) {
        const uint32_t protection = mem::QueryAddressProtection(uint32_t(page));
        if (protection != read_write && (write || protection != read_only)) return false;
    }
    return true;
}

}  // namespace

KERNEL_EXPORT(345, XcModExp, 5) {
    const uint32_t output = a[0], base_address = a[1], exponent_address = a[2], modulus_address = a[3];
    const uint32_t words = a[4];
    const uint64_t size = uint64_t(words) * sizeof(uint32_t);
    if (!words || !AddressFitsWords(output, size) || !AddressFitsWords(base_address, size) ||
        !AddressFitsWords(exponent_address, size) || !AddressFitsWords(modulus_address, size))
        return 0;

    try {
        // Separate storage also supports guest output overlapping any input.
        std::vector<uint32_t> base, exponent, modulus;
        {
            mem::BackingLease backing;
            if (!AllowsWords(output, size, true) || !AllowsWords(base_address, size, false) ||
                !AllowsWords(exponent_address, size, false) || !AllowsWords(modulus_address, size, false))
                return 0;
            base.resize(words);
            exponent.resize(words);
            modulus.resize(words);
            std::memcpy(base.data(), HostPtr(base_address), size_t(size));
            std::memcpy(exponent.data(), HostPtr(exponent_address), size_t(size));
            std::memcpy(modulus.data(), HostPtr(modulus_address), size_t(size));
        }
        std::vector<uint32_t> result(words);
        if (!ComputeModExp(base, exponent, modulus, result)) return 0;
        mem::BackingLease backing;
        if (!AllowsWords(output, size, true)) return 0;
        auto* destination = HostPtr(output);
        const auto writing = temp_recomp::AdmitHostWrite(destination, size_t(size));
        std::memcpy(destination, result.data(), size_t(size));
    } catch (const std::bad_alloc&) {
        return 0;
    }
    return 1;
}
