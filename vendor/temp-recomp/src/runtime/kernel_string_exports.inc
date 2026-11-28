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

// strings

KERNEL_EXPORT(289, RtlInitAnsiString, 2) {
    uint32_t d = a[0], s = a[1];
    size_t n = s ? std::strlen(reinterpret_cast<const char*>(HostPtr(s))) : 0;
    W16(d, uint16_t(n));
    W16(d + 2, uint16_t(s ? n + 1 : 0));
    W32(d + 4, s);
    return 0;
}

KERNEL_EXPORT(290, RtlInitUnicodeString, 2) {
    uint32_t d = a[0], s = a[1];
    size_t n = 0;
    if (s)
        while (R16(s + uint32_t(n) * 2)) n++;
    W16(d, uint16_t(n * 2));
    W16(d + 2, uint16_t(s ? n * 2 + 2 : 0));
    W32(d + 4, s);
    return 0;
}

KERNEL_EXPORT(260, RtlAnsiStringToUnicodeString, 3) {
    uint32_t d = a[0], s = a[1];
    uint16_t n = R16(s);
    uint32_t src = R32(s + 4);
    if (a[2] & 0xFF) {
        uint32_t buf = mem::AllocSystem(n * 2u + 2);
        W32(d + 4, buf);
        W16(d + 2, uint16_t(n * 2 + 2));
    } else if (R16(d + 2) < n * 2) {
        return kBufferTooSmall;
    }
    uint32_t buf = R32(d + 4);
    for (uint16_t i = 0; i < n; i++) W16(buf + i * 2u, G<uint8_t>(src + i));
    if (R16(d + 2) >= n * 2 + 2) W16(buf + n * 2u, 0);
    W16(d, uint16_t(n * 2));
    return kSuccess;
}

KERNEL_EXPORT(308, RtlUnicodeStringToAnsiString, 3) {
    uint32_t d = a[0], s = a[1];
    uint16_t n = R16(s) / 2;
    uint32_t src = R32(s + 4);
    if (a[2] & 0xFF) {
        uint32_t buf = mem::AllocSystem(n + 1u);
        W32(d + 4, buf);
        W16(d + 2, uint16_t(n + 1));
    } else if (R16(d + 2) < n) {
        return kBufferTooSmall;
    }
    uint32_t buf = R32(d + 4);
    for (uint16_t i = 0; i < n; i++) {
        uint16_t c = R16(src + i * 2u);
        G<uint8_t>(buf + i) = c < 0x100 ? uint8_t(c) : '?';
    }
    if (R16(d + 2) > n) G<uint8_t>(buf + n) = 0;
    W16(d, n);
    return kSuccess;
}

KERNEL_EXPORT(286, RtlFreeAnsiString, 1) {
    uint32_t buf = R32(a[0] + 4);
    if (buf) mem::FreeSystem(buf);
    W32(a[0] + 4, 0);
    W16(a[0], 0);
    W16(a[0] + 2, 0);
    return 0;
}

static int CompareStrings(uint32_t s1, uint32_t s2, bool ci) {
    std::string a1 = ReadAnsiString(s1), a2 = ReadAnsiString(s2);
    size_t n = std::min(a1.size(), a2.size());
    for (size_t i = 0; i < n; i++) {
        int c1 = uint8_t(a1[i]), c2 = uint8_t(a2[i]);
        if (ci) {
            c1 = std::toupper(c1);
            c2 = std::toupper(c2);
        }
        if (c1 != c2) return c1 - c2;
    }
    return int(a1.size()) - int(a2.size());
}

KERNEL_EXPORT(270, RtlCompareString, 3) { return uint32_t(CompareStrings(a[0], a[1], a[2] & 0xFF)); }
KERNEL_EXPORT(279, RtlEqualString, 3) { return CompareStrings(a[0], a[1], a[2] & 0xFF) == 0; }
KERNEL_EXPORT(316, RtlUpperChar, 1) { return uint32_t(std::toupper(int(a[0] & 0xFF))) & 0xFF; }
KERNEL_EXPORT(313, RtlUpcaseUnicodeChar, 1) {
    uint16_t c = uint16_t(a[0]);
    return c < 0x80 ? uint32_t(std::toupper(c)) : c;
}

KERNEL_EXPORT(269, RtlCompareMemoryUlong, 3) {
    uint32_t src = a[0], len = a[1] & ~3u, pat = a[2], n = 0;
    while (n < len && R32(src + n) == pat) n += 4;
    return n;
}
