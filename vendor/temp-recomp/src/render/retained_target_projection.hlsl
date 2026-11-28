cbuffer C : register(b1) {
    uint4 Logical;       // width, height, stencil write bit, unused
    uint4 OldTarget;     // width, height, extra width in guest pixels, unused
    uint4 NewTarget;
    uint4 GuestLayout;   // encoding, row pitch in bytes, Morton X mask, Morton Y mask
};
Texture2D<float4> Values : register(t0);
Texture2D<uint2> Stencil : register(t1);
Buffer<uint> GuestWords : register(t2);

float4 vs(uint vertex : SV_VertexID) : SV_Position {
    float2 texcoord = float2((vertex << 1) & 2, vertex & 2);
    return float4(texcoord * float2(2, -2) + float2(-1, 1), 0, 1);
}

uint Boundary(int guest, uint logical, uint native, uint extra) {
    int extent = int(2 * (logical + extra));
    int edge = clamp(guest * 2 + int(extra), 0, extent);
    return uint(edge) * native / uint(extent);
}

bool OldSample(uint pixel, uint logical, uint oldNative, uint newNative, uint oldExtra, uint newExtra,
               out uint sample) {
    // Invert the destination's rounded pixel boundaries. Fractional
    // centres can span two guest cells when the viewport is widened.
    int relativeHalf = int(((pixel + 1) * (2 * (logical + newExtra)) - 1) / newNative) - int(newExtra);
    int guest = relativeHalf >> 1;
    int oldEdge = guest * 2 + int(oldExtra);
    if (oldEdge + 2 <= 0 || oldEdge >= int(2 * (logical + oldExtra))) {
        sample = 0;
        return false;
    }
    uint oldBegin = Boundary(guest, logical, oldNative, oldExtra);
    uint oldEnd = Boundary(guest + 1, logical, oldNative, oldExtra);
    uint newBegin = Boundary(guest, logical, newNative, newExtra);
    uint newEnd = Boundary(guest + 1, logical, newNative, newExtra);
    // Scale within each guest pixel's host interval. Reuse the nearest
    // sample for a subpixel interval rounded to zero on the old target.
    sample = min(oldBegin, oldNative - 1);
    if (oldEnd > oldBegin)
        sample = oldBegin + ((2 * (pixel - newBegin) + 1) * (oldEnd - oldBegin) - 1) /
            (2 * (newEnd - newBegin));
    return true;
}

bool Project(uint2 pixel, out uint2 source) {
    bool x = OldSample(pixel.x, Logical.x, OldTarget.x, NewTarget.x, OldTarget.z, NewTarget.z, source.x);
    bool y = OldSample(pixel.y, Logical.y, OldTarget.y, NewTarget.y, 0, 0, source.y);
    return x && y;
}

static const uint D16 = 1;
static const uint D24 = 2;
static const uint F16 = 3;
static const uint F24 = 4;

bool GuestPixel(uint2 pixel, out uint2 logical) {
    const int2 halfPosition = int2(((pixel + 1) * (2 * (Logical.xy + uint2(NewTarget.z, 0))) - 1) /
                                   NewTarget.xy) - int2(NewTarget.z, 0);
    const int2 cell = halfPosition >> 1;
    logical = uint2(cell);
    return all(cell >= 0) && all(logical < Logical.xy);
}

uint Centre(uint pixel, uint logical, uint native, uint extra) {
    uint extent = 2 * (logical + extra);
    uint base = (2 * pixel + extra) * native;
    uint lower = base / extent;
    uint upper = (base + 2 * native) / extent;
    uint nearest = (base + native - 1) / extent;
    return lower < upper ? clamp(nearest, lower, upper - 1) : nearest;
}

uint2 OldCentre(uint2 logical) {
    return uint2(Centre(logical.x, Logical.x, OldTarget.x, OldTarget.z),
                 Centre(logical.y, Logical.y, OldTarget.y, 0));
}

uint Deposit(uint value, uint mask) {
    uint result = 0;
    while (mask) {
        uint bit = mask & (0u - mask);
        result |= (value & 1) ? bit : 0;
        mask ^= bit;
        value >>= 1;
    }
    return result;
}

bool TwoByteDepth() {
    return GuestLayout.x == D16 || GuestLayout.x == F16;
}

uint GuestWord(uint2 logical) {
    uint unit = TwoByteDepth() ? 2 : 4;
    uint address = GuestLayout.y
        ? (logical.y * GuestLayout.y + logical.x * unit)
        : ((Deposit(logical.x, GuestLayout.z) | Deposit(logical.y, GuestLayout.w)) * unit);
    uint word = GuestWords[address >> 2];
    return unit == 2 ? (word >> ((address & 2) * 8)) & 0xffffu : word;
}

uint PublishedDepth(float normalized) {
    if (GuestLayout.x == F24)
        return normalized >= 1.0f ? 0xffffffu : (uint)(normalized * 16777216.0f);
    if (GuestLayout.x == F16) {
        if (normalized < asfloat(0x37000c01u)) return 0;
        precise float scaled = normalized * 511.9375f;
        return min(0xffffu, (max(asuint(scaled), 0x3c000800u) - 0x3c000000u + (1u << 10)) >> 11);
    }
    precise float scaled = normalized * 16777215.0f;
    uint code = (uint)round(scaled);
    if (GuestLayout.x == D24) return code;
    int high = int(code >> 8);
    int residual = int(code & 255u) * 65535 - high * 255;
    return uint(high + int(residual > 8388607) - int(residual < -8388607));
}

float GuestDepth(uint code) {
    if (GuestLayout.x == F24) return float(code) * (1.0f / 16777216.0f);
    if (GuestLayout.x == F16) return code ? asfloat(0x3c000000u + (code << 11)) / 511.9375f : 0;
    if (GuestLayout.x == D16) return float(code) / 65535.0f;
    return float(code) / 16777215.0f;
}

float4 CopyColor(float4 position : SV_Position) : SV_Target {
    uint2 source;
    return Project(uint2(position.xy), source) ? Values.Load(int3(source, 0)) : float4(0, 0, 0, 0);
}

float ResolveDepth(uint2 position, uint2 source) {
    const float previous = Values.Load(int3(source, 0)).r;
    if (!GuestLayout.x) return previous;
    uint2 logical = 0;
    if (!GuestPixel(position, logical)) return previous;
    const uint word = GuestWord(logical);
    const uint code = TwoByteDepth() ? word : word >> 8;
    const uint published = PublishedDepth(Values.Load(int3(OldCentre(logical), 0)).r);
    return code == published ? previous : GuestDepth(code);
}

uint ResolveStencil(uint2 position, uint2 source) {
    uint previous = Stencil.Load(int3(source, 0)).g;
    uint2 logical = 0;
    if (GuestLayout.x && !TwoByteDepth() && GuestPixel(position, logical)) {
        uint edited = GuestWord(logical) & 255u;
        if (edited != Stencil.Load(int3(OldCentre(logical), 0)).g) previous = edited;
    }
    return previous;
}

float CopyDepth(float4 position : SV_Position) : SV_Depth {
    uint2 source = 0;
    const uint2 pixel = uint2(position.xy);
    if (!Project(pixel, source)) return 1.0;
    return ResolveDepth(pixel, source);
}

void CopyStencilBit(float4 position : SV_Position) {
    uint2 source;
    uint2 pixel = uint2(position.xy);
    if (!Project(pixel, source) || !(ResolveStencil(pixel, source) & Logical.z)) discard;
}
