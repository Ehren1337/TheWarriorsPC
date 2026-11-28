// Portable native float4 register packing. Source rows contain16 float4s;
// enabled registers are copied in ascending order into existing output storage.
// Source must not alias output. Float payload bits, including NaNs, are preserved.
#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>
namespace temp_recomp {
inline void PackFloat4Registers(std::span<const float> source, uint32_t count,
                               uint16_t mask, std::vector<float>& output) {
    if (count > source.size()/64) throw std::invalid_argument("Short float4 register rows");
    const size_t stride = size_t(std::popcount(mask))*4;
    if (stride && count > output.max_size()/stride) throw std::length_error("Packed register size overflow");
    output.resize(size_t(count)*stride);
    if (!count || !mask) return;
    if (mask==0xffff) { std::memcpy(output.data(),source.data(),size_t(count)*64*sizeof(float)); return; }
    struct Run { uint8_t source, destination, floats; };
    std::array<Run,8> runs{};
    unsigned used=0, offset=0;
    for (uint32_t bits=mask; bits;) {
        const unsigned first=std::countr_zero(bits);
        const unsigned slots=std::countr_one(bits>>first);
        const unsigned floats=slots*4;
        runs[used++]={uint8_t(first*4),uint8_t(offset),uint8_t(floats)};
        offset+=floats;
        bits &= ~(((1u<<slots)-1)<<first);
    }
    for (uint32_t row=0;row<count;++row) {
        const float* from=source.data()+size_t(row)*64;
        float* to=output.data()+size_t(row)*stride;
        for (unsigned i=0;i<used;++i)
            std::memcpy(to+runs[i].destination,from+runs[i].source,size_t(runs[i].floats)*sizeof(float));
    }
}
} // namespace temp_recomp
