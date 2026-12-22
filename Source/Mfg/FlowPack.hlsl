// SPDX-License-Identifier: GPL-3.0-or-later
#include "FlowGrid.hlsli"
Texture2D<int2> BA : register(t0);
Texture2D<int2> AB : register(t1);
RWTexture2D<int4> field : register(u0);

[numthreads(8,8,1)]
void main(int2 p : SV_DispatchThreadID)
{
    if (any(p >= grid)) return;
    uint w,h;
    BA.GetDimensions(w,h);
    // Keep the full grid anchored to the source. Replicate the nearest
    // in-picture cell at a coded bar instead of mixing it with black motion.
    int4 rect = activeBounds();
    int2 first = max(0,(rect.xy + 3) >> 2);
    int2 last = min(int2(w,h) - 1, (rect.zw >> 2) - 1);
    if (any(last < first)) { field[p] = 0; return; }
    int4 sum = 0;
    [unroll] for (int y=0; y<2; ++y)
    [unroll] for (int x=0; x<2; ++x) {
        int2 q = clamp(p*2+1+int2(x,y),first,last);
        sum += int4(AB[q],BA[q]);
    }
    // Average four S10.5 vectors in half pixels. Only clamp after projection.
    field[p] = int4(round(sum/64.0));
}
