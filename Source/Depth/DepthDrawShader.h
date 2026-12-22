// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

inline constexpr char DepthDrawShader[] = R"(
Texture2D<float2> NewDepth : register(t0);
Texture2D<float2> EndpointB : register(t1);
Texture2D<float2> MotionBA : register(t2);
Texture2D<int4> ActivePicture : register(t5);
SamplerState Linear : register(s0);

cbuffer Settings : register(b0) {
    float4 Picture; // origin and extent in consumer pixels
    float4 DepthSettings; // rotation, reverse Z, active bounds, output depth span
    float2 InverseToDepth; // scale and bias, zero scale selects legacy R
    float Phase; // zero for ordinary expansion
};

float2 ModelUV(float2 uv) {
    return DepthSettings.x > 0.5 ? float2(1.0 - uv.y, uv.x) : uv;
}

bool Inside(float2 p, float4 bounds) {
    return all(p >= bounds.xy) && all(p < bounds.zw);
}

float4 Bounds() {
    float4 bounds = float4(Picture.xy, Picture.xy + Picture.zw);
    if (DepthSettings.z > 0.5) {
        const float4 active = ActivePicture.Load(int3(0, 0, 0));
        bounds = float4(max(bounds.xy, active.xy), min(bounds.zw, active.zw));
    }
    return bounds;
}

float PhaseDepth(float2 p, float4 bounds) {
    // MotionBA is anchored at B. Refine the B coordinate once before gathering both maps.
    float2 v0 = MotionBA.Load(int3(int2(p), 0));
    float2 b0 = p - (1.0 - Phase) * v0;
    float2 v = Inside(b0, bounds) ? MotionBA.SampleLevel(Linear, b0 / Picture.zw, 0) : v0;
    float2 a = p + Phase * v;
    float2 b = p - (1.0 - Phase) * v;
    bool validA = Inside(a, bounds);
    bool validB = Inside(b, bounds);
    if (!validA && !validB) return 1.0;
    float qa = NewDepth.SampleLevel(Linear, (a - Picture.xy) / Picture.zw, 0).g;
    float qb = EndpointB.SampleLevel(Linear, (b - Picture.xy) / Picture.zw, 0).g;
    // A large relative depth step or flow jump can straddle an occlusion.
    // Prefer the closer time sample there, without inventing an intermediate surface.
    float jump = abs(qa - qb) / max(max(qa, qb), 1e-6);
    float2 dv = v - v0;
    float reject = max(smoothstep(0.15, 0.35, jump), smoothstep(4.0, 64.0, dot(dv, dv)));
    float weight = lerp(Phase, step(0.5, Phase), reject);
    float q = !validA ? qb : (!validB ? qa : lerp(qa, qb, weight));
    return 1.0 - saturate(mad(q, InverseToDepth.x, InverseToDepth.y));
}

float RawExpand(float4 pos : SV_POSITION) : SV_TARGET {
    bool perspective = InverseToDepth.x > 0.0;
    bool reverseZ = DepthSettings.y > 0.5;
    float4 bounds = Bounds();
    if (!Inside(pos.xy, bounds)) return perspective ? (reverseZ ? 0.0 : 1.0) : 0.5;
    [branch] if (Phase > 0.0) return PhaseDepth(pos.xy, bounds);
    float2 samples = NewDepth.SampleLevel(Linear, ModelUV((pos.xy - Picture.xy) / Picture.zw), 0);
    if (perspective) {
        float d = saturate(mad(samples.g, InverseToDepth.x, InverseToDepth.y));
        return reverseZ ? d : 1.0 - d;
    }
    float depth = samples.r;
    if (DepthSettings.y > 0.5) depth = 1.0 - depth;
    return 0.5 + (depth - 0.5) * (DepthSettings.w / 0.12);
}
)";
