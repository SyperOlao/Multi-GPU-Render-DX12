#include "VoxelQuad.hlsli"
#if defined(VOXEL_SHADOW)
#include "Shadows.hlsl"
#elif defined(VOXEL_NORMALS)
#include "DrawNormals.hlsl"
#else
#define VOXEL 1
#include "Default.hlsl"
#endif

ByteAddressBuffer quads : register(t0, space3);

#ifdef VOXEL_GRID
GridVertexOut
#else
VertexOut
#endif
IndirectVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    QuadVertex q = ExpandQuad(quads.Load(instance * 4), vertex);
    VertexIn vin = (VertexIn)0;
    vin.PosL = q.position;
    vin.TexC = q.uv;
#ifndef VOXEL_SHADOW
    vin.NormalL = q.normal;
#endif
#ifdef VOXEL
    vin.Layer = q.layer;
#endif
#ifdef VOXEL_GRID
    return GridVS(vin, q.corner);
#else
    return VS(vin);
#endif
}
