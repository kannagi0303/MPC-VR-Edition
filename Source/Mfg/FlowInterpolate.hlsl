// SPDX-License-Identifier: GPL-3.0-or-later
// RGB playback variant of MFlowFps. Sample at half-pixel positions directly
// on the two originals instead of allocating full 2x RGB superframes.
#include "FlowGrid.hlsli"
Texture2D<int4> field : register(t0);
Texture2D<int4> history : register(t1);
Texture2D<int4> future : register(t2);
Texture2D<uint> mask : register(t3);
Texture2D<float4> A : register(t4);
Texture2D<float4> B : register(t5);
RWTexture2D<float4> candidate : register(u0);

// pel=2, sharp=2. Reconstruct only the requested RGB samples instead of
// allocating two 2x superframes. Filter vertically before horizontally.
float3 sixTap(float3 a, float3 b, float3 c, float3 d, float3 e, float3 f)
{
    return saturate(((a+f) + 5.0*(4.0*(c+d)-(b+e))) / 32.0);
}
float3 columnSample(Texture2D<float4> tex, int2 p, bool halfY, int4 rect)
{
    p = clamp(p,rect.xy,rect.zw-1);
    float3 center = tex.Load(int3(p,0)).rgb;
    [branch] if (halfY) {
        center = sixTap(tex.Load(int3(p.x,max(p.y-2,rect.y),0)).rgb,
                  tex.Load(int3(p.x,max(p.y-1,rect.y),0)).rgb, center,
                  tex.Load(int3(p.x,min(p.y+1,rect.w-1),0)).rgb,
                  tex.Load(int3(p.x,min(p.y+2,rect.w-1),0)).rgb,
                  tex.Load(int3(p.x,min(p.y+3,rect.w-1),0)).rgb);
    }
    return center;
}
float3 samplePel(Texture2D<float4> tex, int2 pos, int4 rect)
{
    int2 p = pos >> 1;
    bool halfY = (pos.y & 1) != 0;
    float3 center = columnSample(tex,p,halfY,rect);
    [branch] if ((pos.x & 1) != 0) {
        center = sixTap(columnSample(tex,p-int2(2,0),halfY,rect),
                  columnSample(tex,p-int2(1,0),halfY,rect), center,
                  columnSample(tex,p+int2(1,0),halfY,rect),
                  columnSample(tex,p+int2(2,0),halfY,rect),
                  columnSample(tex,p+int2(3,0),halfY,rect));
    }
    return center;
}

float4 vectorAt(int2 b, bool aux)
{
    return aux ? int4(future[b].xy,history[b].zw) : field[b];
}
int4 project(int2 p, int2 b, float2 f, bool aux, int4 rect)
{
    float4 v = lerp(lerp(vectorAt(b,aux),vectorAt(b+int2(1,0),aux),f.x),
                    lerp(vectorAt(b+int2(0,1),aux),vectorAt(b+1,aux),f.x),f.y);
    // Scale the complete displacement first. A full endpoint vector can
    // cross an edge while both intermediate sample positions remain valid.
    int4 s = int4(v+sign(v)*.5);
    int4 pos = 2*p.xyxy + ((s*int4(256-time256,256-time256,time256,time256)) >> 8);
    return clamp(pos, 2*rect.xyxy, 2*(rect.zwzw-1));
}
float occluded(int2 b, float2 f)
{
    float lo = lerp(float(mask[b]),float(mask[b+int2(1,0)]),f.x);
    float hi = lerp(float(mask[b+int2(0,1)]),float(mask[b+1]),f.x);
    return floor(lerp(lo,hi,f.y)+.5)/255;
}
[numthreads(8,8,1)]
void main(int2 p : SV_DispatchThreadID)
{
    uint w,h;
    candidate.GetDimensions(w,h);
    if (any(p >= int2(w,h))) return;
    int4 rect = activeBounds();
    if (any(p < rect.xy) || any(p >= rect.zw)) { candidate[p]=A[p]; return; }

    float2 inv = 1.0/float2(w,h);
    float2 q = clamp((p+.5)*grid*inv-.5,0,grid-1);
    int2 b = min(int2(q),grid-2);
    float2 f = q-b;
    int4 pos = project(p,b,f,false,rect);
    float3 a = samplePel(A,pos.zw,rect);
    float3 c = samplePel(B,pos.xy,rect);
    float m = occluded(b+int2(grid.x,0),f), n = occluded(b,f);
    float3 aa=c, cc=a;
    [branch] if (useExtra && m+n>0) {
        int4 e = project(p,b,f,true,rect);
        // Compare clamped half-pixel positions on the same original. At a
        // matching position the existing sample is already a clamp endpoint.
        [branch] if (m > 0 && any(e.xy != pos.xy))
            aa = clamp(samplePel(B,e.xy,rect),min(a,c),max(a,c));
        [branch] if (n > 0 && any(e.zw != pos.zw))
            cc = clamp(samplePel(A,e.zw,rect),min(a,c),max(a,c));
    }
    float3 color = lerp(lerp(a,aa,m),lerp(c,cc,n),time256/256.0);
    candidate[p] = float4(color,1);
}
