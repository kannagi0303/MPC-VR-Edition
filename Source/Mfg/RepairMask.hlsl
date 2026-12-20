// SPDX-License-Identifier: GPL-3.0-or-later
// One flag per complete decoded 8x8 tile. Build once per source pair.
Texture2D<int2> Raw : register(t0);
StructuredBuffer<uint2> Tiles : register(t1);
Texture2D<int4> Active : register(t2);
Texture2D<uint> InputMask : register(t3);
RWTexture2D<uint> OutputMask : register(u0);
cbuffer Params : register(b0) {
    uint2 origin, extent;
    uint2 decoded;
    uint stage;
};

[numthreads(8,8,1)]
void main(uint2 p : SV_DispatchThreadID)
{
    if (any(p * 8 >= decoded)) return;
    uint2 first = origin + (p * 8 * extent + decoded - 1) / decoded;
    uint2 end = origin + ((p + 1) * 8 * extent + decoded - 1) / decoded;
    int4 bounds = Active[uint2(0,0)];
    if (any((p+1)*8 > decoded) || any(int2(first) < bounds.xy) || any(int2(end) > bounds.zw)) {
        OutputMask[p] = 0;
        return;
    }
    if (stage != 0) {
        uint neighbors = 0;
        [unroll] for (int y = -1; y <= 1; ++y)
            [unroll] for (int x = -1; x <= 1; ++x)
                neighbors |= InputMask[int2(p) + int2(x,y)];
        // Keep a slow tile beside fast motion, then include its entire rim.
        OutputMask[p] = stage == 1 ? ((InputMask[p] & 1) & (neighbors >> 1)) : neighbors;
        return;
    }

    uint2 counts = Tiles[p.y * ((decoded.x+7)/8) + p.x];
    uint bits = 0;
    [loop] for (uint y = first.y/4; y < (end.y+3)/4; ++y) {
        [loop] for (uint x = first.x/4; x < (end.x+3)/4; ++x) {
            float2 v = Raw[uint2(x,y)];
            float speed2 = dot(v,v); // NVOFA uses 32 units per pixel.
            if (speed2 <= 1024 && (counts.y & 65535) <= 48) bits |= 1;
            if (speed2 >= 4096) bits |= 2;
        }
    }
    OutputMask[p] = bits;
}
