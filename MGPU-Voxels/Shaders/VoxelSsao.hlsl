#include "Ssao.hlsl"

// Keep arithmetic feeding the R16_UNORM target invariant across draw paths.
// One least-significant bit can otherwise differ even for identical depth and normals.
precise float4 VoxelSsaoPS(VertexOut pin) : SV_Target
{
    return PS(pin);
}
