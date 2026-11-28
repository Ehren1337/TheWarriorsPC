Texture2D<float> Depth : register(t0);
Texture2D<uint2> Stencil : register(t1);
RWByteAddressBuffer Destination : register(u0);

cbuffer Layout : register(b0) {
    uint2 LogicalSize;
    uint2 NativeSize;
    uint ExtraWidth;
    uint Encoding;    // D3D12DepthPack::Encoding
};

static const uint D16 = 0;
static const uint F16 = 2;

// The renderer validates the extents before dispatch. The integer projection
// matches the Xbox sample interval used by the native raster and CPU oracle.
uint Sample(uint pixel, uint logicalExtent, uint nativeExtent, uint extraExtent) {
    uint extent = (logicalExtent + extraExtent) * 2;
    uint start = (pixel * 2 + extraExtent) * nativeExtent;
    uint lower = start / extent;
    uint upper = (start + 2 * nativeExtent) / extent;
    uint nearest = (start + nativeExtent - 1) / extent;
    return lower < upper ? clamp(nearest, lower, upper - 1) : nearest;
}

uint2 ProjectDepth(uint2 logical) {
    return uint2(Sample(logical.x, LogicalSize.x, NativeSize.x, ExtraWidth),
                 Sample(logical.y, LogicalSize.y, NativeSize.y, 0));
}

uint Depth24(uint2 texel) {
    precise float scaled = Depth.Load(int3(texel, 0)) * 16777215.0f;
    return (uint)round(scaled);
}

uint Depth16(uint2 logical) {
    uint2 texel = ProjectDepth(logical);
    if (Encoding == F16) {
        float normalized = Depth.Load(int3(texel, 0));
        // First normalized float at or above half of the smallest nonzero
        // Xbox F16 value. The immediately preceding float rounds to zero.
        if (normalized < asfloat(0x37000c01u)) return 0;
        precise float scaled = normalized * 511.9375f;
        uint bits = max(asuint(scaled), 0x3c000800u);
        return min(0xffffu, (bits - 0x3c000000u + (1u << 10)) >> 11);
    }
    uint depth = Depth24(texel);
    int high = int(depth >> 8);
    // 65535 * 256 == 16777215 - 255. The residual fits signed 32 bits.
    int residual = int(depth & 255) * 65535 - high * 255;
    return uint(high + int(residual > 8388607) - int(residual < -8388607));
}

[numthreads(8, 8, 1)]
void PackDepth(uint3 dispatch : SV_DispatchThreadID) {
    if (dispatch.y >= LogicalSize.y) return;
    if (Encoding == D16 || Encoding == F16) {
        uint pairs = (LogicalSize.x + 1) / 2;
        if (dispatch.x >= pairs) return;
        uint x = dispatch.x * 2;
        uint word = Depth16(uint2(x, dispatch.y));
        if (x + 1 < LogicalSize.x) word |= Depth16(uint2(x + 1, dispatch.y)) << 16;
        Destination.Store((dispatch.y * pairs + dispatch.x) * 4, word);
        return;
    }
    if (dispatch.x >= LogicalSize.x) return;
    uint2 texel = ProjectDepth(dispatch.xy);
    uint depth = Depth24(texel);
    uint stencil = Stencil.Load(int3(texel, 0)).g;
    Destination.Store((dispatch.y * LogicalSize.x + dispatch.x) * 4, (depth << 8) | stencil);
}
