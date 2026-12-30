#include "Common.hlsl"
#include "VoxelQuad.hlsli"
#include "Overcast.hlsli"

// Voxels::SnowCap. Reuses the packed-quad SRV slot for this draw only.
StructuredBuffer<float4> caps : register(t0, space3);
Texture2DArray blockTextures : register(t0, space2);

struct Vertex
{
    float4 position : SV_POSITION;
    float3 world : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    nointerpolation float depth : TEXCOORD1;
};

Vertex VS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    float4 cap = caps[instance];
    float3 eye = worldBuffer.EyePosW-cap.xyz;
    uint face = vertex < 6 ? 3 : vertex < 12 ? (eye.x>0 ? 1 : 0) : (eye.z>0 ? 5 : 4);
    QuadVertex q = ExpandQuad(face<<20,vertex%6);
    float depth = cap.w;
    if (worldBuffer.padding>0)
        depth *= 1-smoothstep(25,32,length(eye.xz));

    Vertex o;
    o.depth = depth;
    o.world = cap.xyz + float3(q.position.x,(q.position.y+.5)*depth,q.position.z);
    o.position = mul(float4(o.world,1),worldBuffer.ViewProj);
    o.normal = q.normal;
    o.uv = face==3 ? o.world.xz*.5 : float2(q.uv.x,q.uv.y*depth);
    return o;
}

// Periodic in the 16-block rebase interval. Thin patches keep their shape
// as the viewer moves, with the same edges during accumulation and thaw.
float Drift(float2 p, float frequency)
{
    float2 grid = floor(p*frequency);
    float2 f = smoothstep(0,1,frac(p*frequency));
    float4 x = frac((grid.x+float4(0,1,0,1))/(16*frequency));
    float4 z = frac((grid.y+float4(0,0,1,1))/(16*frequency));
    float4 h = frac(sin(x*137.1+z*313.7)*4375.5);
    float2 row = lerp(h.xz,h.yw,f.x);
    return lerp(row.x,row.y,f.y);
}

float SnowPattern(Vertex p)
{
    float patch = .65*Drift(p.world.xz,1)+.25*Drift(p.world.xz,4)+.10*Drift(p.world.xz,16);
    clip(p.depth-.001-.095*patch);
    return patch;
}

float4 NormalsPS(Vertex p) : SV_Target
{
    if (p.depth<.096) SnowPattern(p);
    return float4(mul(p.normal,(float3x3)worldBuffer.View),0);
}

float4 PS(Vertex p) : SV_Target
{
    float3 snow = blockTextures.Sample(gsamAnisotropicWrap,float3(p.uv,SNOW_TILE)).rgb;
    float patch = SnowPattern(p);

    float3 toEye = normalize(worldBuffer.EyePosW-p.world);
    float shadow = CalcShadowFactor(mul(float4(p.world,1),worldBuffer.ShadowTransform));
    float ao = ssaoMap.SampleLevel(gsamLinearClamp,p.position.xy*worldBuffer.InvRenderTargetSize,0).r;
    float3 albedo = lerp(snow,float3(.96,.985,1),.55)*(.92+.12*patch);
    Material mat = {float4(albedo,1),float3(.025,.025,.025),.12};
    float3 light = ComputeLighting(worldBuffer.Lights,mat,p.world,p.normal,toEye,float3(shadow,1,1)).rgb;
    // Powder scatters the diffuse light from the cloudy sky, strongest on top.
    float sky = (1-worldBuffer.AmbientLight.a)*(.47+.53*p.normal.y);
    float3 ambient = worldBuffer.AmbientLight.rgb+float3(.37,.40,.34)*sky;
    float3 color = ao*ambient*albedo+light;
    float radius = worldBuffer.padding;
    if (radius>0) {
        float haze = smoothstep(radius-16,radius+10,length(p.world.xz-worldBuffer.EyePosW.xz));
        color = lerp(color,WeatherSky(SkyMap.SampleLevel(gsamLinearWrap,-toEye,0).rgb),haze);
    }
    return float4(color,1);
}
