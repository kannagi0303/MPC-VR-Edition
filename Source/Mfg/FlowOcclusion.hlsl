// SPDX-License-Identifier: GPL-3.0-or-later
#include "FlowGrid.hlsli"
Texture2D<int4> field : register(t0);
RWTexture2D<uint> mask : register(u0);

int blocks(int v) { return (v + (v<0 ? 4095 : 0)) >> 12; }

// Project converging vector boundaries along each axis, independently in each direction.
[numthreads(8,8,1)]
void main(int2 id : SV_DispatchThreadID)
{
    if (id.x >= grid.x*2 || id.y >= grid.y) return;
    int side = id.x >= grid.x ? 1 : 0;
    int2 offset = int2(side*grid.x,0), p = id-offset;
    int phase = side ? time256 : 256-time256;
    // Each grid element covers the central two 4x4 cells on either axis.
    int4 rect = activeBounds();
    int2 center = p * 8 + 8;
    if (any(center + 4 <= rect.xy) || any(center - 4 >= rect.zw)) return;
    int4 v = field[p];
    [unroll] for (int axis=0; axis<2; ++axis) {
        int2 dir = axis ? int2(0,1) : int2(1,0);
        if (p[axis]+1 >= grid[axis] || center[axis]+4 >= rect[axis+2]) continue;
        int hi = v[axis+2*side], lo = field[p+dir][axis+2*side];
        if (lo >= hi) continue;
        int first = p[axis] + blocks(lo*phase);
        int last = min(grid[axis]-1,p[axis]+blocks(hi*phase)+1);
        uint value = min(255u,uint(hi-lo)*255u/20u);
        [loop] for (int q=max(0,first); q<=last; ++q)
            InterlockedMax(mask[id+dir*(q-p[axis])],value);
    }
}
