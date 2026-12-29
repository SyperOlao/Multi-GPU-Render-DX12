#include "Common.hlsl"

#ifdef VOXEL
Texture2DArray blockTextures : register(t0, space2);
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

float4 PS(VertexOut pin) : SV_Target
{
    MaterialData matData = materialData[objectBuffer.materialIndex];
    float4 diffuseAlbedo = matData.DiffuseAlbedo;
    float3 fresnelR0 = matData.FresnelR0;
    float roughness = matData.Roughness;
    pin.NormalW = normalize(pin.NormalW);
#ifdef VOXEL
    diffuseAlbedo *= blockTextures.Sample(gsamAnisotropicWrap, float3(pin.TexC, pin.Layer));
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
    return litColor;

    float3 r = reflect(-toEyeW, bumpedNormalW);
    //float4 reflectionColor = SkyMap.Sample(gsamLinearWrap, r);
    float3 fresnelFactor = SchlickFresnel(fresnelR0, bumpedNormalW, r);
    litColor.rgb += shininess * fresnelFactor; // * reflectionColor.rgb;

    //litColor.a = diffuseAlbedo.a;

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
