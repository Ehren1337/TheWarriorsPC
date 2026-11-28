// Contiguous square Morton P8 mips. The final 1x1 block is word-aligned.
ByteAddressBuffer encoded : register(t0);
ByteAddressBuffer palette : register(t1);
#ifdef TEMP_RECOMP_PACKED_PALETTE_128
RWTexture2DArray<uint4> output[8] : register(u0);
static const uint starts[4] = {0u,64u,80u,84u};
static const uint offsets[8] = {0u,16384u,20480u,21504u,21760u,21824u,21840u,21844u};
#else
RWTexture2DArray<uint4> output[6] : register(u0);

static const uint starts[6] = {0u,256u,320u,336u,340u,341u};
static const uint offsets[6] = {0u,65536u,81920u,86016u,87040u,87296u};
#endif

uint morton_axis(uint x) {
    x &= 0x55555555u;
    x = (x | (x >> 1u)) & 0x33333333u;
    x = (x | (x >> 2u)) & 0x0f0f0f0fu;
    return (x | (x >> 4u)) & 0x00ff00ffu;
}
uint4 colour(uint index) {
    const uint argb = palette.Load(index * 4u);
    return uint4((argb >> 16u) & 255u, (argb >> 8u) & 255u, argb & 255u, argb >> 24u);
}

[numthreads(64,1,1)] void main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    const uint g = group.x;
#ifdef TEMP_RECOMP_PACKED_PALETTE_128
    uint mip;
    uint quad;
    if (g == 85u) {
        // The 8x8, 4x4, 2x2 and 1x1 tails share the final group.
        if (lane >= 22u) return;
        if (lane == 21u) {
            output[7][uint3(0u, 0u, 0u)] = colour(encoded.Load(offsets[7]) & 255u);
            return;
        }
        mip = 4u + uint(lane >= 16u) + uint(lane >= 20u);
        quad = lane - (mip == 4u ? 0u : mip == 5u ? 16u : 20u);
    } else {
        mip = uint(g >= 64u) + uint(g >= 80u) + uint(g >= 84u);
        quad = (g - starts[mip]) * 64u + lane;
    }
#else
    const uint mip = uint(g >= 256u) + uint(g >= 320u) + uint(g >= 336u) + uint(g >= 340u) + uint(g >= 341u);
    const uint quad = (g - starts[mip]) * 64u + lane;
    if (mip == 5u && quad >= 16u) return;
#endif
    const uint x = morton_axis(quad) << 1u;
    const uint y = morton_axis(quad >> 1u) << 1u;
    const uint bits = encoded.Load(offsets[mip] + 4u * quad);
    output[mip][uint3(x, y, 0u)] = colour(bits & 255u);
    output[mip][uint3(x + 1u, y, 0u)] = colour((bits >> 8u) & 255u);
    output[mip][uint3(x, y + 1u, 0u)] = colour((bits >> 16u) & 255u);
    output[mip][uint3(x + 1u, y + 1u, 0u)] = colour(bits >> 24u);
}
