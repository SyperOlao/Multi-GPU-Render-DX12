#include "Common.hlsl"
#include "Overcast.hlsli"
#include "VoxelQuad.hlsli"

struct WaterQuad { float3 origin; uint word; uint drops; float visibility; };
StructuredBuffer<WaterQuad> surfaces : register(t0, space3);
Texture2DArray blockTextures : register(t0, space2);

struct WaterVertex
{
    float4 position : SV_POSITION;
    float3 world : POSITION;
    float3 normal : NORMAL;
    float3 uv : TEXCOORD;
    float2 edge : TEXCOORD1;
    nointerpolation float4 effect : TEXCOORD2;
};

#include "Weather.hlsli"

WaterVertex VS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    WaterQuad surface = surfaces[instance];
    if (surface.word & 0x80000000u) return EffectVertex(surface,vertex);
    QuadVertex q = ExpandQuad(surface.word, vertex);
    q.position.y -= ((surface.drops >> (8*q.corner)) & 255u) / 128.0;
    if (q.normal.y > 0 && surface.drops != 0) {
        float4 d = float4(surface.drops & 255u, (surface.drops >> 8) & 255u,
                          (surface.drops >> 16) & 255u, surface.drops >> 24) / 128.0;
        q.normal = normalize(float3((d.w+d.z-d.x-d.y)*0.5, 1, (d.y+d.z-d.x-d.w)*0.5));
    }
    WaterVertex o;
    o.effect = float4(0,0,0,surface.visibility);
    o.world = q.position + surface.origin;
    o.position = mul(float4(o.world,1), worldBuffer.ViewProj);
    o.normal = q.normal;
    o.uv = float3(q.uv, q.layer);
    o.edge = float2(q.corner == 1 || q.corner == 2, q.corner >= 2);
    return o;
}

float4 WaterColor(WaterVertex p, bool front)
{
    // Periodic in the chunk size so a render-origin shift preserves the phase.
    float t = worldBuffer.TotalTime;
    float2 phase = p.world.xz * (6.2831853/16.0);
    float2 ripple = float2(sin(dot(phase,float2(5,3))+1.7*t),
                           cos(dot(phase,float2(-4,7))-1.3*t));
    float2 uv = p.uv.xy + 0.016*ripple;
    if (p.normal.y == 0) uv.y -= 0.7*t;
    float4 water = blockTextures.Sample(gsamAnisotropicWrap, float3(uv,p.uv.z));
    float3 eye = normalize(worldBuffer.EyePosW - p.world);
    float3 normal = normalize(p.normal + float3(ripple.x,0,ripple.y)*0.055*abs(p.normal.y));
    if (!front) normal = -normal;
    float grazing = pow(1.0 - saturate(dot(normal, eye)), 5.0);
    float3 reflected = WeatherSky(SkyMap.Sample(gsamLinearWrap, reflect(-eye,normal)).rgb);
    float light = CalcShadowFactor(mul(float4(p.world,1), worldBuffer.ShadowTransform));
    float3 tint = water.rgb * (0.62 + 0.38 * light) * (.58+.42*worldBuffer.AmbientLight.a);
    // The underside is visible while submerged. It transmits the sky above.
    float3 color = front ? lerp(tint, reflected, 0.10 + 0.58 * grazing) : tint;
    float radius = worldBuffer.padding;
    float haze = radius>0 ? smoothstep(radius-16, radius+10, length(p.world.xz-worldBuffer.EyePosW.xz)) : 0;
    return float4(color, p.effect.w * (1-haze) * saturate(water.a + 0.35 * grazing));
}

float4 PS(WaterVertex p, bool front : SV_IsFrontFace) : SV_Target
{
    if (p.effect.x>0) return EffectColor(p);
    return WaterColor(p,front);
}

float4 GridPS(WaterVertex p, bool front : SV_IsFrontFace) : SV_Target
{
    if (p.effect.x>0) return EffectColor(p);
    float4 color = WaterColor(p, front);
    float2 d = min(p.edge, 1-p.edge) / max(fwidth(p.edge), 0.000001);
    return lerp(float4(1,0.12,0.04,1), color, smoothstep(0.65,1.35,min(d.x,d.y)));
}
