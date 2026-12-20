// SPDX-License-Identifier: GPL-3.0-or-later
#include "RepairCommon.hlsli"
RWTexture2D<float> Seed : register(u0);

[numthreads(16,8,1)]
void main(uint2 p : SV_DispatchThreadID)
{
    if (any(p < origin) || any(p >= origin+extent)) return;
    // The output pass searches up to three pixels beyond a selected tile.
    // Include the rim in this dispatch so it never reads stale seed weights.
    uint2 lo = Tile(max(int2(p)-3, int2(origin)));
    uint2 hi = Tile(min(p+3, origin+extent-1));
    [branch] if (!(Mask[lo] | Mask[hi] | Mask[uint2(lo.x,hi.y)] | Mask[uint2(hi.x,lo.y)])) return;
    Seed[p] = 0;
    if (any(p < origin+10) || any(p+10 >= origin+extent)) return;
    int3 a = RGB(A[p]), b = RGB(B[p]);
    int d = Difference(a,b);
    int excess = Excess(Y(a),Y(b),Y(RGB(G[p])));
    [branch] if (d > 28 || excess <= 16) return;

    // Require stable neighbors and both bright and dark stroke support.
    int support = 0, bright = 0, dark = 0, ink = 0;
    [unroll] for (int i=0; i<8; ++i) {
        int2 q = int2(p) + 2*directions[i];
        support += Difference(RGB(A[q]),RGB(B[q])) <= 24;
        [unroll] for (int j=3; j<=9; j+=3) {
            q = int2(p) + j*directions[i];
            int3 u = RGB(A[q]), v = RGB(B[q]);
            bool stable = Difference(u,v) <= 22;
            bright += stable && min(Y(u),Y(v)) >= 185;
            dark += stable && max(Y(u),Y(v)) <= 48;
            // A shaded moving surface can also border a bright window.
            // Require an actual near-black outline shared by both endpoints.
            ink += stable && max(Y(u),Y(v)) <= 16 && all(max(u,v) <= 32);
        }
    }
    if (support >= 7 && bright >= 4 && dark >= 4 && ink >= 2)
        Seed[p] = saturate((excess-16)/20.0) * saturate((29-d)/9.0);
}
