// SPDX-License-Identifier: GPL-3.0-or-later
#include "RepairCommon.hlsli"
Texture2D<float> Seed : register(t4);

// Replaces the 1:1 copy/conversion shader. Keep the original G alpha.
float4 main(float4 pos : SV_POSITION) : SV_TARGET
{
    uint2 p = uint2(pos.xy);
    float4 g = G[p];
    if (any(p < origin+4) || any(p+4 >= origin+extent)) return g;
    [branch] if (!Mask[Tile(p)]) return g;
    float w = Seed[p];
    float4 a = A[p], b = B[p];
    int ya = Y(RGB(a)), yb = Y(RGB(b));
    [branch] if (!Stroke(ya,yb)) return g;
    int excess = Excess(ya,yb,Y(RGB(g)));
    [branch] if (w == 0 && excess > 24 && Difference(RGB(a),RGB(b)) <= 22) {
        int votes = 0;
        [unroll] for (int i=0; i<8; ++i) {
            [loop] for (int j=1; j<=3; ++j) {
                int2 q = int2(p) + j*directions[i];
                int3 u = RGB(A[q]), v = RGB(B[q]);
                if (Difference(u,v)>22 || abs(Y(u)-ya)>30 || abs(Y(v)-yb)>30) break;
                if (Seed[q]>0) { ++votes; break; }
            }
        }
        if (votes >= 2) w = saturate((excess-24)/20.0);
    }
    return float4(lerp(g.rgb, lerp(a.rgb,b.rgb,phase), w), g.a);
}
