#include "VoxelQuad.hlsli"

// Layout in bytes: packed quads, 32-byte header, padded 18^3 block IDs.
// The header contains DRAW, attempted quads, overflow, draw count and padding.
RWByteAddressBuffer mesh : register(u0);
RWByteAddressBuffer scratch : register(u1);
static const uint Materials = VOXEL_MATERIALS;
static const uint Slices = 6 * 16;
static const uint PartitionBytes = (1 + 16 * 16) * 4;
cbuffer Settings : register(b0)
{
    uint header;
    uint capacity;
    uint mergeFaces;
    uint padding;
    uint4 blockTable[(VOXEL_MATERIALS + 4) / 4];
};

uint Info(uint id)
{
    return blockTable[id / 4][id % 4];
}

uint Layer(uint id, uint face)
{
    // Faces 2 and 3 are -Y and +Y. All other faces use the side tile.
    uint shift = face == 2 ? 16 : face == 3 ? 8 : 0;
    return (Info(id) >> shift) & 255;
}

uint Block(uint index)
{
    uint word = mesh.Load(header + 32 + (index & ~3u));
    return (word >> ((index & 3) * 8)) & 255;
}

void EmitUnitFace(uint quad)
{
    uint index;
    mesh.InterlockedAdd(header + 16, 1, index);
    if (index < capacity)
        mesh.Store(4 * index, quad);
}

// One group per oriented slice, one 16-bit row mask per material and v.
groupshared uint rows[Materials * 16];

void MergeRows(uint face, uint slice, uint material)
{
    uint base = material * 16;
    uint layer = Layer(material + 1, face);
    uint address = ((face * 16 + slice) * Materials + material) * PartitionBytes;
    uint count = 0;
    // Same scan order as VoxelMesher::MergeRows. Consume only the covered
    // bits of a wider row so the remaining cells can start other rectangles.
    uint v = 0;
    [loop] while (v < 16)
    {
        uint row = rows[base + v];
        if (!row)
        {
            ++v;
            continue;
        }
        uint u = firstbitlow(row);
        uint width = firstbitlow(~(row >> u));
        uint run = ((1u << width) - 1) << u;
        rows[base + v] = row & ~run;
        uint height = 1;
        [loop] while (v + height < 16)
        {
            uint next = rows[base + v + height];
            if ((next & run) != run) break;
            rows[base + v + height] = next & ~run;
            ++height;
        }
        ++count;
        scratch.Store(address + count * 4, PackQuad(face, slice, u, v, width, height, layer));
    }
    scratch.Store(address, count);
}

[numthreads(16, 16, 1)]
void Build(uint3 group : SV_GroupID, uint3 tid : SV_GroupThreadID, uint i : SV_GroupIndex)
{
    uint slice = group.x, face = group.y;
    uint u = tid.x, v = tid.y;
    uint3 p = VoxelCell(face, slice, u, v) + 1;
    uint center = (p.x * 18 + p.y) * 18 + p.z;
    uint stepSize = face < 2 ? 324 : face < 4 ? 18 : 1;
    uint neighbor = (face & 1) ? center + stepSize : center - stepSize;
    uint owner = Block(center);
    uint type = (Info(owner) >> 24) > (Info(Block(neighbor)) >> 24) ? owner : 0;

    if (!mergeFaces)
    {
        if (type) EmitUnitFace(PackQuad(face, slice, u, v, 1, 1, Layer(type, face)));
        return;
    }

    for (uint r = i; r < Materials * 16; r += 256) rows[r] = 0;
    GroupMemoryBarrierWithGroupSync();
    if (type) InterlockedOr(rows[(type - 1) * 16 + v], 1u << u);
    GroupMemoryBarrierWithGroupSync();

    // A single owner per material preserves the greedy dependencies.
    if (i < Materials) MergeRows(face, slice, i);
}

void WriteHeader(uint count)
{
    bool overflow = count > capacity;
    // Never submit a partial surface or address a quad outside the allocation.
    mesh.Store4(header, uint4(6, overflow ? 0 : count, 0, 0));
    mesh.Store(header + 20, overflow ? 1 : 0);
    mesh.Store(header + 24, count && !overflow ? 1 : 0);
}

// Equal depth at a shared edge makes draw order observable in the normal
// buffer. Compact partitions in CPU Binary Greedy order.
// One lane per oriented slice, independent of the number of materials.
groupshared uint ends[Slices];

[numthreads(Slices, 1, 1)]
void Finish(uint i : SV_GroupIndex)
{
    if (!mergeFaces)
    {
        if (i == 0) WriteHeader(mesh.Load(header + 16));
        return;
    }

    uint address = i * Materials * PartitionBytes;
    uint count = 0;
    [loop] for (uint m = 0; m < Materials; ++m)
        count += scratch.Load(address + m * PartitionBytes);
    // Inclusive prefix sum. Read the previous step before any lane writes.
    ends[i] = count;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint step = 1; step < Slices; step *= 2)
    {
        // SM5 can evaluate both branches, so keep the index in range.
        uint prior = i >= step ? ends[max(i, step) - step] : 0;
        GroupMemoryBarrierWithGroupSync();
        ends[i] += prior;
        GroupMemoryBarrierWithGroupSync();
    }

    uint first = ends[i] - count;
    [loop] for (uint material = 0; material < Materials; ++material)
    {
        uint part = address + material * PartitionBytes;
        uint size = scratch.Load(part);
        [loop] for (uint q = 0; q < size && first + q < capacity; ++q)
            mesh.Store((first + q) * 4, scratch.Load(part + (q + 1) * 4));
        first += size;
    }
    if (i == Slices - 1)
    {
        mesh.Store(header + 16, ends[i]);
        WriteHeader(ends[i]);
    }
}
