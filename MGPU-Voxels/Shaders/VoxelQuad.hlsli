// One word per quad. Coordinates refer to the first solid cell in the rectangle.
// Faces come in (-,+) pairs for X,Y,Z. The in-plane axes match CPU FacePlanes.
uint3 VoxelCell(uint face, uint slice, uint u, uint v)
{
    uint3 xyz = face < 2 ? uint3(slice, v, u) : face < 4 ? uint3(u, slice, v) : uint3(u, v, slice);
    return xyz;
}

uint PackQuad(uint face, uint slice, uint u, uint v, uint width, uint height, uint layer)
{
    return u | (v << 4) | (slice << 8) | ((width - 1) << 12) | ((height - 1) << 16)
           | (face << 20) | (layer << 23);
}

struct QuadVertex
{
    float3 position;
    float3 normal;
    float2 uv;
    float layer;
    uint corner;
};

QuadVertex ExpandQuad(uint word, uint vertex)
{
    uint face = (word >> 20) & 7;
    uint u = word & 15, v = (word >> 4) & 15, slice = (word >> 8) & 15;
    uint width = ((word >> 12) & 15) + 1, height = ((word >> 16) & 15) + 1;

    // Match CreateBox's winding and texture orientation, including top and bottom.
    static const uint corners[6] = {0, 1, 2, 0, 2, 3};
    uint corner = corners[vertex];
    uint du = corner >= 2, dv = corner == 1 || corner == 2;
    if (face == 0) du = 1 - du;
    if (face == 2 || face == 5) { uint tmp = du; du = dv; dv = tmp; }

    QuadVertex result;
    result.position = float3(VoxelCell(face, slice + (face & 1), u + du * width, v + dv * height)) - 0.5;
    result.normal = float3(VoxelCell(face, 1, 0, 0)) * ((face & 1) ? 1.0 : -1.0);
    uint texU = face == 0 || face == 2 || face == 5 ? 1 - du : du;
    result.uv = float2(texU * width, (1 - dv) * height);
    result.layer = (word >> 23) & 255;
    result.corner = corner;
    return result;
}
