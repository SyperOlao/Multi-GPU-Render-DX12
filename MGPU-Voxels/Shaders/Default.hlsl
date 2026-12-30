#include "Common.hlsl"

#ifdef VOXEL
#include "Overcast.hlsli"
#include "VoxelLeaves.hlsli"
cbuffer TerrainColumns : register(b2, space2)
{
    uint4 columnMap[64];
};

float3 TerrainColor(uint mode, uint column)
{
    float height = (column & 255u) / 255.0f;
    float temperature = ((column >> 8u) & 255u) / 255.0f;
    float humidity = ((column >> 16u) & 255u) / 255.0f;
    uint biome = (column >> 24u) & 3u;
    if (mode == 3u) {
        float3 water = float3(0.018, 0.075, 0.23);
        float3 coast = float3(0.05, 0.55, 0.39);
        float3 hill = float3(0.91, 0.62, 0.16);
        if (height < 0.5) return lerp(water, coast, smoothstep(0.37, 0.5, height));
        if (height < 0.7) return lerp(coast, hill, (height - 0.5) / 0.2);
        return lerp(hill, float3(1,1,1), smoothstep(0.7, 0.95, height));
    }
    if (mode == 4u) {
        float3 mid = float3(1,0.84,0.46);
        return temperature < 0.5 ? lerp(float3(0.025,0.21,0.91),mid,temperature*2)
                                 : lerp(mid,float3(0.85,0.028,0.01),temperature*2-1);
    }
    if (mode == 5u)
        return lerp(float3(0.95,0.64,0.19),float3(0.005,0.10,0.66),humidity);
    if (biome == 0u) return float3(0.44,0.76,0.11);
    if (biome == 1u) return float3(0.01,0.24,0.10);
    if (biome == 2u) return float3(0.97,0.49,0.10);
    return float3(0.77,0.86,1);
}
#endif

struct VertexIn
{
    float3 PosL : POSITION;
    float3 NormalL : NORMAL;
    float2 TexC : TEXCOORD;
#ifdef VOXEL
    float Layer : TEXCOORD1;
#else
    float3 TangentU : TANGENT;
#endif
};

struct VertexOut
{
    float4 PosView : SV_POSITION;
    float4 ShadowPosH : POSITION0;
    float4 SsaoPosH : POSITION1;
    float3 PosW : POSITION2;
    float3 NormalW : NORMAL;
#ifdef VOXEL
    nointerpolation float Layer : TEXCOORD2;
#else
    float3 TangentW : TANGENT;
#endif
    float2 TexC : TEXCOORD;
};

struct GridVertexOut
{
    VertexOut Surface;
    float2 QuadUV : TEXCOORD1;
};

VertexOut VS(VertexIn vin)
{
    VertexOut vout = (VertexOut)0.0f;

    MaterialData matData = materialData[objectBuffer.materialIndex];

    float4 posW = mul(float4(vin.PosL, 1.0f), objectBuffer.World);
    vout.PosW = posW.xyz;

    vout.NormalW = mul(vin.NormalL, (float3x3)objectBuffer.World);

    vout.PosView = mul(posW, worldBuffer.ViewProj);

#ifdef VOXEL
    vout.Layer = vin.Layer;
#else
    vout.TangentW = mul(vin.TangentU, (float3x3)objectBuffer.World);
#endif

    float4 texC = mul(float4(vin.TexC, 0.0f, 1.0f), objectBuffer.TexTransform);
    vout.TexC = mul(texC, matData.MatTransform).xy;

    // Generate projective tex-coords to project SSAO map onto scene.
    vout.SsaoPosH = mul(posW, worldBuffer.ViewProjTex);


    // Generate projective tex-coords to project shadow map onto scene.
    vout.ShadowPosH = mul(posW, worldBuffer.ShadowTransform);

    return vout;
}

#ifdef GRASS_SIDE_TILE
float4 SampleTerrain(VertexOut pin)
{
    bool capped = pin.Layer == GRASS_SIDE_TILE || pin.Layer == SNOW_SIDE_TILE;
    float2 uv = pin.TexC;
    // Break up rows of identical stones and tufts. The phase repeats every
    // 16 blocks so rebasing the world by whole chunks keeps the pattern fixed.
    float3 phase = pin.PosW * (6.2831853 / 16.0);
    float2 shift = 0.14 * sin(float2(dot(phase, float3(2, 3,-1)),
                                    dot(phase, float3(3,-1, 2))));
    if (pin.Layer != RINGS_TILE && pin.Layer != BARK_TILE)
        uv += capped ? float2(shift.x, 0) : shift;

    // Wrap each block separately on a merged side. Clamping prevents the
    // grass or snow at the top from bleeding into the soil at the bottom.
    float2 dx = ddx(uv), dy = ddy(uv);
    if (capped)
        return blockTextures.SampleGrad(gsamAnisotropicClamp, float3(frac(uv), pin.Layer), dx, dy);
    return blockTextures.SampleGrad(gsamAnisotropicWrap, float3(uv, pin.Layer), dx, dy);
}
#endif

float4 PS(VertexOut pin) : SV_Target
{
    MaterialData matData = materialData[objectBuffer.materialIndex];
    float4 diffuseAlbedo = matData.DiffuseAlbedo;
    float3 fresnelR0 = matData.FresnelR0;
    float roughness = matData.Roughness;
    pin.NormalW = normalize(pin.NormalW);
#ifdef VOXEL
    // Stable screen-space coverage preserves opaque depth writes during a
    // transition. The shared PS also handles GPU-built chunks and cutouts.
    if (objectBuffer.gObjPad0 < 255u) {
        float noise = frac(52.9829189 * frac(dot(floor(pin.PosView.xy), float2(.06711056,.00583715))));
        clip(float(objectBuffer.gObjPad0) - 255.0 * noise - .001);
    }
#ifdef GRASS_SIDE_TILE
    float4 tile = SampleTerrain(pin);
#else
    float4 tile = blockTextures.Sample(gsamAnisotropicWrap, float3(pin.TexC, pin.Layer));
#endif
#ifdef LEAF_TILE
    ClipLeaf(tile.a);
#endif
    if (worldBuffer.debugMap >= 3.0f) {
        // Pick the owning voxel on a side face, including a merged multi-cell quad.
        float2 local = pin.PosW.xz - objectBuffer.World[3].xz - pin.NormalW.xz * 0.01f;
        uint2 cell = (uint2)clamp(floor(local + 0.5f), 0.0f, 15.0f);
        uint index = cell.x * 16u + cell.y;
        uint column = columnMap[index / 4u][index % 4u];
        if ((column & 0x80000000u) != 0u) {
            float shade = 0.68f + 0.32f * saturate(dot(pin.NormalW, float3(0.5,1,0.25)));
            return float4(TerrainColor((uint)worldBuffer.debugMap, column) * shade, 1.0f);
        }
    }
    diffuseAlbedo.rgb *= tile.rgb;
    float3 bumpedNormalW = pin.NormalW;
    float shininess = 0.1f;
#else
    diffuseAlbedo *= texturesMaps[matData.DiffuseMapIndex].Sample(gsamAnisotropicWrap, pin.TexC);
#ifdef ALPHA_TEST
    clip(diffuseAlbedo.a - 0.3f);
#endif
    float4 normalMapSample = texturesMaps[matData.NormalMapIndex].Sample(gsamAnisotropicWrap, pin.TexC);
    float3 bumpedNormalW = NormalSampleToWorldSpace(normalMapSample.rgb, pin.NormalW, pin.TangentW);
    float shininess = (1.0f - roughness) * normalMapSample.a;
#endif


    float3 toEyeW = normalize(worldBuffer.EyePosW - pin.PosW);

    pin.SsaoPosH /= pin.SsaoPosH.w;
    float ambientAccess = ssaoMap.Sample(gsamLinearClamp, pin.SsaoPosH.xy, 0.0f).r;


    float4 ambient = ambientAccess * worldBuffer.AmbientLight * diffuseAlbedo;


    // Only the first light casts a shadow.
    float3 shadowFactor = float3(1.0f, 1.0f, 1.0f);
    shadowFactor[0] = CalcShadowFactor(pin.ShadowPosH);


    Material mat = {diffuseAlbedo, fresnelR0, shininess};
    float4 directLight = ComputeLighting(worldBuffer.Lights, mat, pin.PosW,
                                         bumpedNormalW, toEyeW, shadowFactor);

    float4 litColor = ambient + directLight;


    litColor.a = diffuseAlbedo.a;
#ifdef VOXEL
    // Tie the horizon to the continuous camera position, not the chunk index.
    float radius = worldBuffer.padding;
    float distanceXZ = length(pin.PosW.xz - worldBuffer.EyePosW.xz);
    [branch] if (radius > 0 && distanceXZ > radius-16) {
        float haze = smoothstep(radius-16, radius+10, distanceXZ);
        litColor.rgb = lerp(litColor.rgb, WeatherSky(SkyMap.SampleLevel(gsamLinearWrap,-toEyeW,0).rgb), haze);
    }
#endif
    return litColor;
}

GridVertexOut GridVS(VertexIn vin, uint vertexID : SV_VertexID)
{
    GridVertexOut vout;
    vout.Surface = VS(vin);

    // Both voxel meshers emit four consecutive, unshared vertices per quad.
    uint corner = vertexID % 4u;
    vout.QuadUV = float2(corner == 1u || corner == 2u, corner >= 2u);
    return vout;
}

float4 GridPS(GridVertexOut pin) : SV_Target
{
    float2 edge = min(pin.QuadUV, 1.0f - pin.QuadUV);
    float2 uvPerPixel = max(fwidth(pin.QuadUV), 0.000001f);
    float2 pixelDistance = edge / uvPerPixel;
    float outline = 1.0f - smoothstep(0.65f, 1.35f, min(pixelDistance.x, pixelDistance.y));

    float4 surface = PS(pin.Surface);
    surface.rgb = lerp(surface.rgb, float3(1.0f, 0.12f, 0.04f), outline);
    return surface;
}
