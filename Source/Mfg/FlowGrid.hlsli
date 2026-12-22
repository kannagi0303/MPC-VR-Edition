// SPDX-License-Identifier: GPL-3.0-or-later
// One vector per overlapping 16x16 block, in half pixels.
cbuffer Params : register(b0) {
    int2 origin, limit, grid;
    int time256, useExtra;
};

Texture2D<int4> Active : register(t6);
int4 activeBounds()
{
    int4 rect = Active.Load(int3(0,0,0));
    return int4(max(origin,rect.xy),min(limit,rect.zw));
}
