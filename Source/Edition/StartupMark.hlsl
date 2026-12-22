// SPDX-License-Identifier: GPL-3.0-or-later
Texture2D<float> Title : register(t0);
SamplerState LinearClamp : register(s0);
cbuffer Animation : register(b0) {
    float seconds;
    float texelsPerPixel;
    float peak;
    float padding;
};

float4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD) : SV_TARGET
{
    float2 p = uv * float2(1280,400);
    bool gold = p.y > 258;
    bool small = p.y < 122;
    float reveal = gold ? smoothstep(2.12,2.94,seconds) :
        (small ? smoothstep(.06,.82,seconds) : smoothstep(0,.64,seconds));
    float fade = smoothstep(3.62,4.96,seconds);
    float spread = gold ? .126*(1-reveal) : (small ? .158 : .094)*(1-smoothstep(.08,1.63,seconds));
    uv.x = .5+(uv.x-.5)/(1+spread);

    // Lower mip levels soften the entrance without a separate blur pass.
    float focus = 1-smoothstep(0,.74,seconds);
    float lod = log2(max(texelsPerPixel,1+20*focus+7*smoothstep(4,4.95,seconds)));
    float ink = Title.SampleLevel(LinearClamp,uv,lod);
    float shadow = Title.SampleLevel(LinearClamp,uv-float2(0,texelsPerPixel/400),lod+1);
    if (gold) {
        float reach = 228*smoothstep(2.33,3.25,seconds);
        float2 dist = float2(abs(abs(p.x-640)-275-reach*.5)-reach*.5,abs(p.y-308)-1.6);
        float rule = saturate(.5-max(dist.x,dist.y)/texelsPerPixel);
        ink = max(ink,rule*.88);
    }
    float sweep = (p.x+.37*p.y+140-(seconds-1.36)*1500)/116;
    float shine = exp(-sweep*sweep);
    float light = shine*66-(small ? 9 : 18*abs((p.y-143)/80-.36));
    float3 color = gold ? float3(250,210,144) : float3(241,235,216)+float3(1,1,1.3)*light;
    float visibility = reveal*(1-fade);
    float alpha = ink*visibility*(.91+.09*shine);
    // Renderer blend state uses ONE, SRC_ALPHA with inverse coverage.
    return float4(saturate(color/255)*peak*alpha,(1-alpha)*(1-.46*visibility*shadow));
}
