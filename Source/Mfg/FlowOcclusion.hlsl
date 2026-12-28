// SPDX-License-Identifier: GPL-3.0-or-later
#include "FlowGrid.hlsli"
Texture2D<int4> field : register(t0);
RWTexture2D<uint> mask : register(u0);

// One writer per cell and direction. X and Y strengths occupy one byte each.
#ifdef FLOW_STORE_EDGES
RWTexture2D<uint> edges : register(u1);
#elif defined(FLOW_REUSE_EDGES)
Texture2D<uint> edges : register(t1);
#endif

int blocks(int v) { return (v + (v<0 ? 4095 : 0)) >> 12; }

// Full A->B->A (or B->A->B) round trip, independent of the generated phase.
// Packed vectors use half pixels, with 16 half pixels between grid centers.
float roundTripConfidence(int2 cell, int2 motion, int side, int2 firstCell, int2 lastCell)
{
    int2 end16 = cell * 16 + motion;
    // Exclude partial cells replicated by FlowPack and never clamp a miss.
    if (any(cell < firstCell) || any(cell > lastCell) ||
        any(end16 < firstCell * 16) || any(end16 > lastCell * 16)) return 0.0;

    int4 opposite = field[(end16 + 8) >> 4];
    float2 reverse = side ? opposite.xy : opposite.zw;
    float2 v = float2(motion);
    float2 error = v + reverse;
    // Confidence starts fading at 1-2 pixels and reaches zero at twice that error.
    float tolerance2 = min(16.0, 4.0 + 0.01 * (dot(v,v) + dot(reverse,reverse)));
    return 1.0 - smoothstep(tolerance2, 4.0 * tolerance2, dot(error,error));
}

// Project converging vector boundaries along each axis, independently in each direction.
[numthreads(8,8,1)]
void main(int2 id : SV_DispatchThreadID)
{
    if (id.x >= grid.x*2 || id.y >= grid.y) return;
    int side = id.x >= grid.x ? 1 : 0;
    int2 offset = int2(side*grid.x,0), p = id-offset;
    int phase = side ? time256 : 256-time256;
#ifdef FLOW_REUSE_EDGES
    uint strengths = edges[id];
    if (!strengths) return;
#else
    // Each grid element covers the central two 4x4 cells on either axis.
    int4 rect = activeBounds();
    int2 center = p * 8 + 8;
    if (any(center + 4 <= rect.xy) || any(center - 4 >= rect.zw)) {
#ifdef FLOW_STORE_EDGES
        edges[id] = 0;
#endif
        return;
    }
    uint strengths = 0;
#endif
    int4 v = field[p];
    [unroll] for (int axis=0; axis<2; ++axis) {
        int2 dir = axis ? int2(0,1) : int2(1,0);
#ifdef FLOW_REUSE_EDGES
        // Only the first phase can mark a valid, converging neighbor.
        uint value = (strengths >> (8*axis)) & 255u;
        if (!value) continue;
#else
        if (p[axis]+1 >= grid[axis] || center[axis]+4 >= rect[axis+2]) continue;
#endif
        int4 neighbor = field[p+dir];
        int hi = v[axis+2*side], lo = neighbor[axis+2*side];
#ifndef FLOW_REUSE_EDGES
        if (lo >= hi) continue;
#endif
        int first = p[axis] + blocks(lo*phase);
        int last = min(grid[axis]-1,p[axis]+blocks(hi*phase)+1);
#ifndef FLOW_REUSE_EDGES
        uint value = min(255u,uint(hi-lo)*255u/20u);
        // Only soften existing convergence. Never expand the extra RGB sampling
        // region, and keep one-step quantization noise and saturated masks intact.
        [branch] if (hi-lo >= 2 && hi-lo < 20) {
            // The central 8x8 support spans [8*p+4, 8*p+12).
            int2 firstCell = (rect.xy + 3) >> 3;
            int2 lastCell = min(grid-1, (rect.zw - 12) >> 3);
            float a = roundTripConfidence(p, side ? v.zw : v.xy, side, firstCell, lastCell);
            float b = roundTripConfidence(p+dir, side ? neighbor.zw : neighbor.xy, side, firstCell, lastCell);
            float relief = 0.25 * min(a,b) * saturate((20.0 - (hi-lo)) / 12.0);
            value -= uint(float(value) * relief);
        }
#ifdef FLOW_STORE_EDGES
        // Save even when this phase projects entirely outside the picture.
        strengths |= value << (8*axis);
#endif
#endif
        [loop] for (int q=max(0,first); q<=last; ++q)
            InterlockedMax(mask[id+dir*(q-p[axis])],value);
    }
#ifdef FLOW_STORE_EDGES
    edges[id] = strengths;
#endif
}
