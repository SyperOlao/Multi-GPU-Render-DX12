#include "../Shaders/VoxelQuad.hlsli"

ByteAddressBuffer quads : register(t0, space3);

// Stream out the same expansion as the renderer, before any camera transform.
struct Capture
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float3 tangent : TANGENT;
};

Capture VS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    QuadVertex q = ExpandQuad(quads.Load(instance * 4), vertex);
    Capture result = {q.position, q.normal, q.uv, float3(q.layer, 0, 0)};
    return result;
}
