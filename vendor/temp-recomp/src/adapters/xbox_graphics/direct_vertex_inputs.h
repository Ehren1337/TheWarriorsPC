// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// The 5849 library's direct vertex inputs. SelectVertexShaderDirect and SetVertexShaderInputDirect copy the title's
// 16 attribute rows {stream, offset, type, tessellation} into one library record (its rows at +0x14) and continue
// in SelectVertexShader or SetVertexShaderInput with the record's handle, record | 1, or with 0 for no rows.
// SetVertexShaderInput takes each attribute's address from a {buffer, stride, offset} input and the handle's rows
// and keeps them for every later draw until it is called with handle 0: while the device's dirty flags hold
// 0x40000000 a draw sets neither the stream table's addresses nor its base vertex (Call of Duty 3: the draw flush
// 0x4A07E8, SetVertexShaderInput 0x4983B0).
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>

namespace xdk {
constexpr uint32_t kDirectInputsDirty5849 = 0x40000000u;
constexpr unsigned kDirectInputStreams5849 = 16;
struct DirectStreamInput5849 {
    uint32_t buffer = 0, stride = 0, offset = 0;
};
static_assert(sizeof(DirectStreamInput5849) == 12);

// The 0x37-byte body both direct functions share (Call of Duty 3 0x497C20 and 0x497E40): rep movsd of 0x40
// dwords to record + 0x14, the handle record | 1 through ECX (select) or EDX (input) into the first argument, or 0
// for a null table, then a jump. Returns the one target both jumps reach.
inline uint32_t DirectVertexProducerTarget5849(std::span<const uint8_t> code, uint32_t entry, uint32_t record,
                                               bool input) {
    auto reject = [] { throw std::invalid_argument("Unsupported direct vertex input producer"); };
    if (code.size() < 0x37 || record < 0x10000 || (record & 3) || uint64_t(record) + 0x114 > UINT32_MAX) reject();
    static constexpr uint8_t head[] = {0x56, 0x8b, 0x74, 0x24, 0x08, 0x85, 0xf6, 0x74,
                                       0x20, 0x57, 0xb9, 0x40, 0x00, 0x00, 0x00, 0xbf};
    if (std::memcmp(code.data(), head, sizeof(head))) reject();
    const struct {
        unsigned at;
        uint8_t value;
    } fixed[] = {{20, 0xf3}, {21, 0xa5}, {22, 0x5f}, {23, 0x5e}, {24, uint8_t(input ? 0xba : 0xb9)},
                 {29, 0x83}, {30, uint8_t(input ? 0xca : 0xc9)}, {31, 0x01}, {32, 0x89},
                 {33, uint8_t(input ? 0x54 : 0x4c)}, {34, 0x24}, {35, 0x04}, {36, 0xe9}, {41, 0x5e},
                 {42, 0xc7}, {43, 0x44}, {44, 0x24}, {45, 0x04}, {46, 0}, {47, 0}, {48, 0}, {49, 0}, {50, 0xe9}};
    for (auto [at, value] : fixed)
        if (code[at] != value) reject();
    uint32_t destination, base, near, far;
    std::memcpy(&destination, code.data() + 16, 4);
    std::memcpy(&base, code.data() + 25, 4);
    std::memcpy(&near, code.data() + 37, 4);
    std::memcpy(&far, code.data() + 51, 4);
    if (destination != record + 0x14 || base != record) reject();
    const uint32_t target = entry + 41 + near;
    if (entry + 55 + far != target) reject();
    return target;
}
}  // namespace xdk
