#include "Common.hlsl"
#include "VoxelQuad.hlsli"

struct WaterQuad { float3 origin; uint word; };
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
    WaterVertex o;
    o.effect = 0;
    o.world = q.position + surface.origin;
    o.position = mul(float4(o.world,1), worldBuffer.ViewProj);
    o.normal = q.normal;
    o.uv = float3(q.uv, q.layer);
    o.edge = float2(q.corner == 1 || q.corner == 2, q.corner >= 2);
    return o;
}

float4 WaterColor(WaterVertex p, bool front)
{
    float4 water = blockTextures.Sample(gsamAnisotropicWrap, p.uv);
    float3 eye = normalize(worldBuffer.EyePosW - p.world);
    float3 normal = front ? p.normal : -p.normal;
    float grazing = pow(1.0 - saturate(dot(normal, eye)), 5.0);
    float3 reflected = SkyMap.Sample(gsamLinearWrap, reflect(-eye,normal)).rgb;
    float light = CalcShadowFactor(mul(float4(p.world,1), worldBuffer.ShadowTransform));
    float3 tint = water.rgb * (0.62 + 0.38 * light);
    // The underside is visible while submerged. It transmits the sky above.
    float3 color = front ? lerp(tint, reflected, 0.10 + 0.58 * grazing) : tint;
    return float4(color, saturate(water.a + 0.35 * grazing));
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
