// SPDX-License-Identifier: GPL-3.0-or-later
// One thread per NVOFA cell. The input bindings select the direction.
Texture2D<int2> Raw : register(t0);
StructuredBuffer<uint2> Tiles : register(t1);
Texture2D<int4> Active : register(t2);
Texture2D<float> Current : register(t3);
Texture2D<float> Previous : register(t4);
StructuredBuffer<uint2> NextTiles : register(t5);
SamplerState LinearClamp : register(s0);
RWTexture2D<int2> Result : register(u0);

cbuffer Params : register(b0) {
    int4 picture;       // Full mapped video, before letterbox exclusion
    uint2 decodedSize;  // Relative to the visible decode crop
    uint grid;
    uint hasNextTiles;
};

// DecodedFrameDifference packs sum / >8 and >16 / >32 into two words.
// Reject partial edge tiles and areas containing strong local changes.
bool QuietTile(uint2 tile) {
    if (any(tile * 8 + 8 > decodedSize)) return false;
    uint2 counts = Tiles[tile.y * ((decodedSize.x + 7) >> 3) + tile.x];
    return (counts.x & 65535u) <= 3u * 64u && (counts.x >> 16) <= 4u && counts.y == 0;
}

bool QuietSource(int2 origin, out uint2 first, out uint2 last) {
    uint2 local = uint2(origin - picture.xy);
    uint2 extent = uint2(picture.zw - picture.xy);
    first = local >> 3u;
    last = (local + grid - 1u) >> 3u;
    // Use exact pixel-edge bounds only when the working image was scaled.
    [branch] if (any(extent != decodedSize)) {
        first = (local * decodedSize) / (extent * 8u);
        last = ((local + grid) * decodedSize - 1u) / (extent * 8u);
    }
    bool quiet = all(last <= first + 1u) && QuietTile(first);
    [branch] if (quiet && any(last != first)) {
        quiet = QuietTile(last);
        [branch] if (all(last != first))
            quiet = quiet && QuietTile(uint2(last.x, first.y)) && QuietTile(uint2(first.x, last.y));
    }
    return quiet;
}

// A fixed graphic must stay still on A->B and B->C while the surrounding
// picture changes. Only use complete tiles inside the decoded crop.
bool FixedDetailCandidate(uint2 tile) {
    if (any(tile == 0) || any((tile + 2) * 8 > decodedSize)) return false;
    uint stride = (decodedSize.x + 7) >> 3;
    uint index = tile.y * stride + tile.x;
    // Packed high bits count differences > 8. Require none and mean <= 1.5.
    [branch] if (Tiles[index].x > 96u || NextTiles[index].x > 96u) return false;
    uint moving = 0, persistent = 0;
    [unroll] for (uint i=0; i<4; ++i) {
        uint stepSize = i < 2 ? 1u : stride;
        uint neighbor = (i & 1u) ? index + stepSize : index - stepSize;
        uint count = Tiles[neighbor].x >> 16;
        moving += count >= 6u ? 1u : 0u;
        persistent |= min(count, NextTiles[neighbor].x >> 16) >= 6u ? 1u : 0u;
    }
    return moving >= 2 && persistent != 0;
}

float SpeedSquared(int2 cell) {
    float2 v = float2(Raw.Load(int3(cell, 0)));
    return dot(v,v);
}

// Non-quiet tiles only. Compare displacements in S10.5 units, never across pairs.
void RepairPanOutlier(int2 cell, int2 origin, int4 bounds, inout int2 raw) {
    int2 left = Raw.Load(int3(cell + int2(-1,0),0));
    // A coherent pan normally exits after one extra grid read.
    // Allow the half-pixel consensus spread before the final three-pixel gate.
    [branch] if (all(abs(left - raw) < 80)) return;
    int2 right = Raw.Load(int3(cell + int2(1,0),0));
    [branch] if (any(abs(right - left) > 16)) return;
    int2 up = Raw.Load(int3(cell + int2(0,-1),0));
    int2 down = Raw.Load(int3(cell + int2(0,1),0));
    int2 lo = min(min(left,right),min(up,down));
    int2 hi = max(max(left,right),max(up,down));
    [branch] if (any(hi - lo > 16)) return;

    int2 candidate = int2(round(float2(left + right + up + down) * 0.25));
    float2 shift = float2(candidate) / 32.0;
    float2 pos = float2(origin) + shift;
    // Reject stationary neighborhoods, opposing motion and uncertain edges.
    [branch] if (all(abs(candidate - raw) < 96) ||
        dot(shift,shift) < 4.0 || dot(shift,float2(raw)) <= 0.0 ||
        any(pos < bounds.xy) || any(pos + grid > bounds.zw)) return;

    uint w,h;
    Current.GetDimensions(w,h);
    float2 invSize = 1.0 / float2(w,h);
    float low = 1.0, high = 0.0, worst = 0.0, gain = 0.0, minGain = 1.0;
    [unroll] for (uint i=0; i<4; ++i) {
        int2 p = origin + int2(i & 1, i >> 1) * int(grid >> 1u) + int(grid >> 2u);
        float b = Current.Load(int3(p,0));
        float2 center = float2(p) + 0.5;
        float before = abs(b - Previous.SampleLevel(LinearClamp,(center + float2(raw)/32.0)*invSize,0));
        float after = abs(b - Previous.SampleLevel(LinearClamp,(center + shift)*invSize,0));
        low = min(low,b);
        high = max(high,b);
        worst = max(worst,after);
        gain += before - after;
        minGain = min(minGain,before - after);
    }
    // Require texture and a close match at every probe, including thin edges.
    if (high-low >= 16.0/255.0 && worst <= 6.0/255.0 &&
        minGain >= 0.0 && gain >= 48.0/255.0) raw = candidate;
}

[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint cols,rows;
    Raw.GetDimensions(cols,rows);
    if (id.x >= cols || id.y >= rows) return;
    int2 cell = int2(id.xy);
    int2 raw = Raw.Load(int3(cell,0));
    // Fixed point, 32 units per pixel. Ignore motion below two pixels.
    float2 v = float2(raw) / 32.0;
    [branch] if (dot(v,v) < 4.0) { Result[id.xy] = raw; return; }
    int2 origin = cell * int(grid);
    int4 bounds = Active.Load(int3(0,0,0));
    if (any(origin - int(grid) < bounds.xy) || any(origin + 2 * int(grid) > bounds.zw)) { Result[id.xy] = raw; return; }
    if (any(float2(origin) + v < bounds.xy) || any(float2(origin) + grid + v > bounds.zw)) { Result[id.xy] = raw; return; }
    uint2 first, last;
    [branch] if (!QuietSource(origin,first,last)) {
        RepairPanOutlier(cell,origin,bounds,raw);
        Result[id.xy] = raw;
        return;
    }

    // Preserve the isolated-spike path. A moving neighborhood needs independent
    // evidence of a fixed edge before we override the flow.
    float adjacent = max(max(SpeedSquared(cell + int2(-1,0)), SpeedSquared(cell + int2(1,0))),
                         max(SpeedSquared(cell + int2(0,-1)), SpeedSquared(cell + int2(0,1))));
    bool movingArea = adjacent > 32.0 * 32.0;
    [branch] if (movingArea) {
        if (!hasNextTiles || any(first != last)) { Result[id.xy] = raw; return; }
        [branch] if (!FixedDetailCandidate(first)) { Result[id.xy] = raw; return; }
    }

    // Compare source luma with subpixel samples from its reference.
    uint w,h;
    Current.GetDimensions(w,h);
    float2 invSize = 1.0 / float2(w,h);
    float low = 1.0, high = 0.0, totalStill = 0.0, totalMoved = 0.0;
    uint votes = 0;
    float worstStill = 0.0, minGain = 1.0;
    [unroll] for (uint i=0; i<4; ++i) {
        int2 p = origin + int2(i & 1, i >> 1) * int(grid >> 1u) + int(grid >> 2u);
        float b = Current.Load(int3(p,0));
        float still = abs(b - Previous.Load(int3(p,0)));
        float moved = abs(b - Previous.SampleLevel(LinearClamp, (float2(p) + 0.5 + v) * invSize, 0));
        low = min(low,b);
        high = max(high,b);
        totalStill += still;
        totalMoved += moved;
        worstStill = max(worstStill,still);
        minGain = min(minGain,moved-still);
        votes += (moved > still + (movingArea ? 8.0 : 4.0)/255.0) ? 1u : 0u;
    }
    if (movingArea && (high-low < 40.0/255.0 || worstStill > 4.0/255.0 || minGain < 0.0)) {
        Result[id.xy] = raw;
        return;
    }
    if (votes < 3 || high - low < 12.0/255.0 || totalStill > 16.0/255.0) { Result[id.xy] = raw; return; }
    float confidence = smoothstep(4.0, 16.0, (totalMoved - totalStill) * (255.0 / 4.0));
    Result[id.xy] = int2(round(float2(raw) * (1.0 - confidence)));
}
