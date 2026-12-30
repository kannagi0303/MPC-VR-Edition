// SPDX-License-Identifier: GPL-3.0-or-later
// Layout and coverage artwork: build-support/edition/artwork/EditionBadges.cs
// One logical unit equals one pixel at the 1636 x 915 design size.
// R8 atlas coordinates and row order are authored by EditionBadges.cs.
Texture2D<float> Atlas : register(t0);
SamplerState LinearClamp : register(s0);
cbuffer Animation : register(b0) {
    float timeSec, pixelSize, peak, panelCount; // negative when using the non-refractive fallback
    float4 firstBadge, secondBadge, thirdBadge; // kind, input resolution or FPS, output resolution, target FPS
};

float coverage(float2 p, float scale) {
    float lod = clamp(log2(pixelSize/scale),0,4);
    return Atlas.SampleLevel(LinearClamp,p/float2(1024,2816),lod);
}

float digits(float n) {
    return n>=10000 ? 5 : n>=1000 ? 4 : n>=100 ? 3 : n>=10 ? 2 : 1;
}

// Each character occupies 48 atlas texels with a 29 texel advance.
// Negative resolution codes select the K suffix instead of p.
float number(float2 p, float value, bool resolution, float scale) {
    float n=abs(value);
    float count=digits(n);
    float index=floor(p.x/29);
    if (index<0 || index>=count+(resolution ? 1 : 0)) return 0;
    float exp10=count-1-index;
    float divisor=exp10==4 ? 10000 : exp10==3 ? 1000 : exp10==2 ? 100 : exp10==1 ? 10 : 1;
    float glyph=index==count ? (value<0 ? 11 : 10) : fmod(floor(n/divisor),10);
    return coverage(float2(48*glyph+9.5+p.x-index*29,1937+p.y),scale);
}

float numericLine(float2 p, float4 badge) {
    bool res=badge.x<=3;
    bool single=badge.x==2 || badge.y==0;
    float value=res ? badge.z : badge.w;
    float fromWidth=(digits(abs(badge.y))+(res ? 1 : 0))*29;
    float toWidth=(digits(abs(value))+(res ? 1 : 0))*29;
    float start=single ? 0 : fromWidth+62;
    float end=start+toWidth;
    float s=min(.60,165/(end+(res ? 0 : 96)));
    p.y-=18*(.60-s);
    p/=s;
    if (p.y < -7 || p.y>49) return 0;
    if (!single && p.x<fromWidth) return number(p,badge.y,res,s);
    if (p.x<start) {
        float2 arrow=float2((p.x-fromWidth-31)*1.38,p.y-18);
        return coverage(float2(944,1955)+arrow,s/1.38);
    }
    if (p.x<end) return number(p-float2(start,0),value,res,s);
    if (!res && p.x<end+106)
        return coverage(float2(600+p.x-end-11,1937+p.y),s);
    return 0;
}

// Mode 1..8, shared waveform and compact two-column label sheet.
float2 audioCell(float mode) {
    return mode<=4 ? float2(600,2048+(mode-1)*144) : float2(48,2240+(mode-5)*144);
}

float valueLine(float2 p, float4 badge) {
    float ink=0;
    if (badge.x<=5) {
        ink=numericLine(p,badge);
    } else if (badge.x==11) {
        float scale=badge.y==6 ? .60 : .64;
        float2 q=p/scale;
        if (q.y>=-6 && q.y<=42 && q.x<=280)
            ink=coverage(audioCell(badge.y)+float2(q.x,88+q.y),scale);
    } else {
        // Leave enough width for ENHANCEMENT on narrow panels.
        float scale=badge.x==8 ? .45 : .48;
        float2 q=p/scale;
        if (q.y>=-6 && q.y<=54 && q.x<=380)
            ink=coverage(float2(600+q.x,113+(badge.x-1)*192+q.y),scale);
    }
    return ink;
}

float layer(float2 p, float row, float channel) {
    if (any(p<0) || any(p>=192)) return 0;
    return coverage(p+float2(channel*192,row*192),.346);
}

static const float3 ivory=float3(248,244,226)/255;
static const float3 gold=float3(255,214,149)/255;

float4 icon(float2 p, float4 badge, float t) {
    float row=badge.x==11 ? 2048.0/192.0 : badge.x-1;
    float enter=smoothstep(0,.48,t);
    p+=float2(22,25-30*(1-smoothstep(0,.64,t)));
    float q=1-smoothstep(0,.85,t);
    float2 a=0,b=0,c=0;
    float3 ca=ivory,cb=ivory,cc=gold;
    if (badge.x<=3) {
        b=float2(-30,24)*q;
        c=(float2(119,63)-p)*q*3;
    } else if (badge.x==4) {
        a=float2(58,-30)*q; b=float2(29,-15)*q;
        ca*=.54; cb*=.8;
    } else if (badge.x==5) {
        a.x=-36*q; b.x=-70*q; c.x=-106*q;
        ca=float3(.39,.77,.87); cb=float3(.66,.94,1);
    } else if (badge.x==6) {
        a.y=45*q; ca=lerp(ivory,gold,saturate((p.y-47)/60)); cc=ivory;
    } else if (badge.x==7 || badge.x==8) {
        a.y=32*q; b=float2(-28,-16)*q; c=float2(28,-16)*q;
        ca=gold; cb=float3(.44,.84,.88); cc=float3(.98,.54,.59);
    } else if (badge.x==11) {
        a.y=24*q; b.y=-20*q; c.y=12*q;
        ca=gold; cb=float3(.44,.84,.88); cc=ivory;
    } else {
        b.x=22*q; c.x=-22*q;
    }
    float3 ink=float3(layer(p-a,row,0),layer(p-b,row,1),layer(p-c,row,2));
    if (badge.x<=3) ink.z*=1-q;
    return float4(enter*saturate(ink.x*ca+ink.y*cb+ink.z*cc),
                  enter*saturate(ink.x+ink.y+ink.z));
}

float4 lettering(float2 p, float4 badge, float title, float value) {
    if (p.x<0) {
        float lineMask=saturate(.5+(.5-abs(p.x+15))/pixelSize)*step(abs(p.y-26),25);
        return .255*title*lineMask;
    }
    if (p.y<21) {
        p.x-=7*(1-title);
        if (p.x < -3 || p.y < -3 || p.y>16) return 0;
        float ink=0;
        if (badge.x==11) {
            float2 q=p/.29333333;
            if (q.x<370 && q.x>=-12) ink=coverage(audioCell(badge.y)+float2(q.x,18+q.y),.29333333);
        } else if (badge.w>0 && p.x>104) {
            if (p.x>107 && p.x<164) ink=coverage(float2(702,1942)+(p-float2(109,3))/.30,.30);
        } else {
            float2 q=p/.22;
            if (q.x<400 && q.x>=-12) ink=coverage(float2(600,33+(badge.x-1)*192)+q,.22);
        }
        return float4(ivory,1)*(ink*title);
    }
    return float4(gold,1)*(valueLine(p-float2(0,27+6*(1-value)),badge)*value);
}

// All optical distances are in the same logical coordinates as the artwork.
Texture2D<float4> Back : register(t1);
Texture2D<float> Exposure : register(t2);
static const float bezelWidth=9.5;

float4 main(float4 pos:SV_POSITION,float2 uv:TEXCOORD):SV_TARGET {
    float2 canvas=float2(abs(panelCount)*280,100);
    float2 xy=uv*canvas;
    float idx=floor(xy.x/280);
    float4 badge=idx==0 ? firstBadge : idx==1 ? secondBadge : thirdBadge;
    // Stretch only the fully legible interval. Reflections use the full page clock.
    float t=timeSec-clamp(timeSec-.5,0,.9);
    // A stationary glass edge opens around the center line. The lettering
    // stays at its native size, with the optical rim following the aperture.
    float openAmount=smoothstep(0,.44,t)*(1-smoothstep(2.48,2.8,t));
    if (openAmount<=0) return float4(0,0,0,1);
    float2 p=xy-float2(idx*280+139.5,50);
    float2 halfSize=lerp(float2(104,1),float2(133.5,43),openAmount);
    float radius=min(19.0,halfSize.y);
    float2 v=abs(p)-halfSize+radius;
    float2 ext=max(v,0);
    float depth=radius-length(ext)-min(0,max(v.x,v.y));
    float aa=pixelSize;
    float mask=saturate(depth/aa+.5);
    if(mask<=0)return float4(0,0,0,1);
    float2 normal=any(v>0)?sign(p)*ext/max(length(ext),.0001):(v.x>v.y?float2(sign(p.x),0):float2(0,sign(p.y)));
    float opacity=smoothstep(0,.85,openAmount);
    float glint=(p.x+.47*p.y-lerp(-182,182,smoothstep(0,3.7,timeSec)))/43;
    float sweep=exp(-glint*glint);
    float3 tint=float3(12,21,34)/255+.095*(1-smoothstep(-43,43,p.y));
    float bevel=min(bezelWidth,halfSize.y*.4);
    float edge=saturate(1-depth/bevel);
    float facing=dot(normal,float2(-.6,-.8));
    // Resolve the bright lip and its dark inner cut in screen pixels.
    float d=depth/max(aa,.64);
    float rim=(1-smoothstep(.48,1.35,d))*(.30+.59*saturate(facing+.18));
    float cut=1-smoothstep(.22,1.05,abs(d-1.82));
    float bounce=(1-smoothstep(.1,1.05,abs(d-3.12)))*saturate(-facing);
    float shine=.04*sweep+.26*bounce+.28*rim*sweep;
    // Premultiplied overlay. Only the rim needs a background fetch. The
    // center uses destination blending, preserving the original video.
    float4 pane=0;
    if (edge>0 && panelCount>0) {
        // A single reversed strip meets the undistorted image at the inner
        // edge. Bound the bend and spread corner rays to avoid pinched streaks.
        float bend=bevel*edge*(1.92+.28*edge);
        float2 direction=lerp(normal,p/halfSize,.46);
        float2 offset=direction*bend;
        float3 scene=Back.SampleLevel(LinearClamp,uv-offset/canvas,0).rgb;
        pane=float4(scene,1)*opacity*smoothstep(.16,.87,openAmount);
    }
    float bright=panelCount>0 ? Exposure.Load(int3((int)idx,0,0)) : 1;
    float shadeAlpha=lerp(.45+.31*bright,.21,smoothstep(.54,.94,edge));
    pane=lerp(pane,float4(tint*peak,1),shadeAlpha*opacity);
    pane=lerp(pane,float4(.015,.023,.034,1),.52*cut*opacity);
    pane=lerp(pane,float4(float3(.95,.98,1)*peak,1),opacity*saturate(shine+rim));
    float2 q=p+float2(139.5,50);
    float title=smoothstep(.25,.45,t)*(1-smoothstep(2.36,2.52,t));
    float value=smoothstep(.32,.5,t)*(1-smoothstep(2.30,2.46,t));
    float phase=.85*min(t/.5,saturate((2.77-t)/.42));
    float4 ink=q.x<74?icon((q-float2(21,25))/.346,badge,phase):lettering(q-float2(94,22),badge,title,value);
    ink*=smoothstep(.57,.96,openAmount);
    // Keep the fine lettering legible without darkening the whole pane.
    float2 shade=q-float2(.45,1.15)*pixelSize;
    float shadow=shade.x<74?icon((shade-float2(21,25))/.346,badge,phase).a:
        lettering(shade-float2(94,22),badge,title,value).a;
    pane=lerp(pane,float4(0,0,0,1),.58*shadow*smoothstep(.57,.96,openAmount));
    float4 result=mask*(float4(ink.rgb*peak,ink.a)+pane*(1-ink.a));
    // Renderer uses ONE / SRC_ALPHA, i.e. inverse coverage.
    return float4(result.rgb,1-result.a);
}
