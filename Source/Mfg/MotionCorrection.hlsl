// SPDX-License-Identifier: GPL-3.0-or-later
// One thread per NVOFA cell. Only the downstream MFG input is changed.
Texture2D<int2> Raw : register(t0);
StructuredBuffer<uint2> Tiles : register(t1);
Texture2D<int4> Active : register(t2);
Texture2D<float> Current : register(t3);
Texture2D<float> Previous : register(t4);
SamplerState LinearClamp : register(s0);
RWTexture2D<int2> Result : register(u0);

cbuffer Params : register(b0) {
    int4 picture;       // Full mapped video, before letterbox exclusion
    uint2 decodedSize;  // Relative to the visible decode crop
    uint grid;
};

// DecodedFrameDifference packs sum / >8 and >16 / >32 into two words.
// Reject partial edge tiles and areas containing strong local changes.
bool QuietTile(uint2 tile) {
    if (any(tile * 8 + 8 > decodedSize)) return false;
    uint2 counts = Tiles[tile.y * ((decodedSize.x + 7) >> 3) + tile.x];
    return (counts.x & 65535u) <= 3u * 64u && (counts.x >> 16) <= 4u && counts.y == 0;
}

bool QuietSource(int2 origin) {
    uint2 local = uint2(origin - picture.xy);
    uint2 extent = uint2(picture.zw - picture.xy);
    uint2 first = local >> 3u;
    uint2 last = (local + grid - 1u) >> 3u;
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

float SpeedSquared(int2 cell) {
    float2 v = float2(Raw.Load(int3(cell, 0)));
    return dot(v,v);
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
    if (!QuietSource(origin)) { Result[id.xy] = raw; return; }

    // Only isolated spikes surrounded by near-stationary motion qualify.
    float adjacent = max(max(SpeedSquared(cell + int2(-1,0)), SpeedSquared(cell + int2(1,0))),
                         max(SpeedSquared(cell + int2(0,-1)), SpeedSquared(cell + int2(0,1))));
    [branch] if (adjacent > 32.0 * 32.0) { Result[id.xy] = raw; return; }

    // Compare in the actual MFG luma domain, with subpixel B -> A sampling.
    uint w,h;
    Current.GetDimensions(w,h);
    float2 invSize = 1.0 / float2(w,h);
    float low = 1.0, high = 0.0, totalStill = 0.0, totalMoved = 0.0;
    uint votes = 0;
    [unroll] for (uint i=0; i<4; ++i) {
        int2 p = origin + int2(i & 1, i >> 1) * int(grid >> 1u) + int(grid >> 2u);
        float b = Current.Load(int3(p,0));
        float still = abs(b - Previous.Load(int3(p,0)));
        float moved = abs(b - Previous.SampleLevel(LinearClamp, (float2(p) + 0.5 + v) * invSize, 0));
        low = min(low,b);
        high = max(high,b);
        totalStill += still;
        totalMoved += moved;
        votes += (moved > still + 4.0/255.0) ? 1u : 0u;
    }
    if (votes < 3 || high - low < 12.0/255.0 || totalStill > 16.0/255.0) { Result[id.xy] = raw; return; }
    float confidence = smoothstep(4.0, 16.0, (totalMoved - totalStill) * (255.0 / 4.0));
    Result[id.xy] = int2(round(float2(raw) * (1.0 - confidence)));
}
