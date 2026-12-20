// SPDX-License-Identifier: GPL-3.0-or-later
Texture2D<float4> G : register(t0);
Texture2D<float4> A : register(t1);
Texture2D<float4> B : register(t2);
Texture2D<uint> Mask : register(t3);
cbuffer Params : register(b0) {
    uint2 origin, extent;
    uint2 decoded;
    float phase;
};
static const int2 directions[8] = {
    int2(1,0), int2(-1,0), int2(0,1), int2(0,-1),
    int2(1,1), int2(-1,-1), int2(1,-1), int2(-1,1)
};
// Limit reconstruction to stroke cores and dark outlines. Leave intermediate
// background tones to NGX even if a nearby edge supplied valid seeds.
bool Stroke(int a, int b) { return max(a,b) <= 32 || min(a,b) >= 160; }
uint2 Tile(uint2 p) { return ((p-origin)*decoded/extent) >> 3; }
int3 RGB(float4 c) { return int3(round(c.rgb * 255)); }
int Y(int3 c) { return (54*c.r + 183*c.g + 19*c.b + 128) >> 8; }
int Difference(int3 a, int3 b) {
    int3 d = abs(a-b);
    return max(d.r, max(d.g,d.b));
}
int Excess(int a, int b, int g) { return max(min(a,b)-g, g-max(a,b)); }
