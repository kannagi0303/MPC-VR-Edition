// SPDX-License-Identifier: GPL-3.0-or-later
Texture2D<float4> Back : register(t0);
Texture2D<float> History : register(t1);
SamplerState LinearClamp : register(s0);
cbuffer Meter : register(b0) {
    float panels, peak, deltaSec, resetHistory;
};

// One output pixel per badge. Measure display codes relative to the mark
// white, giving bright patches beneath lettering more weight than shadows.
float main(float4 pos : SV_POSITION) : SV_TARGET {
    int i = (int)pos.x;
    float sum = 0;
    [loop] for (int y=0; y<8; ++y) {
        [loop] for (int x=0; x<16; ++x) {
            float2 p = float2(20+16*x, 22+8*y);
            float2 uv = float2((i+p.x/280)/panels, p.y/100);
            float3 rgb = Back.SampleLevel(LinearClamp,uv,0).rgb;
            float luma = saturate(dot(rgb,float3(.213,.715,.072))/peak);
            sum += luma*luma;
        }
    }
    float target = smoothstep(.26,.81,sqrt(sum/128));
    if (resetHistory>0) return target;
    float previous = History.Load(int3(i,0,0));
    float d = target-previous;
    // A dead band suppresses small changes. Release slowly after flashes.
    float k = 1-exp(-deltaSec/(d>0 ? .085 : .55));
    return previous + (d-clamp(d,-.035,.035))*k;
}
