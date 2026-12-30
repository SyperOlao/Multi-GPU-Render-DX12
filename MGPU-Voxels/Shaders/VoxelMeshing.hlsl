#include "VoxelQuad.hlsli"

// Packed quads, 64-byte MeshHeader (three DRAWs and counters), padded 18^3 IDs.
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
    uint lodLevel;
    uint4 blockTable[(VOXEL_MATERIALS + 4) / 4];
    int firstY, endY;
    uint2 detailMask;
};

ByteAddressBuffer generated : register(t0);
ByteAddressBuffer sides : register(t1);

uint Center(uint3 p)
{
    uint at=(p.x*16+p.y)*16+p.z;
    return (generated.Load(at&~3u)>>((at&3)*8))&255;
}

uint CoarseAddress(uint3 p) { return 4*((p.x*8+p.y)*8+p.z); }

// Same voting and preservation rules as ChunkLod::Reduce. The merge
// scratch is free until Build. One writer owns each 2^3 or 4^3 cell.
[numthreads(4,4,4)]
void ReduceLod(uint3 tid : SV_DispatchThreadID)
{
    uint step=1u<<lodLevel;
    uint3 base=tid*step;
    uint bit=(base.x/4)*16+(base.y/4)*4+base.z/4;
    bool preserve=int(base.y)<firstY || int(base.y+step)>endY ||
                  (detailMask[bit>>5] & (1u<<(bit&31)))!=0;
    uint tops[VOXEL_MATERIALS+1];
    [unroll] for (uint t=0; t<=Materials; ++t) tops[t]=0;
    uint occupied=0;
    [loop] for (uint x=0; x<step; ++x)
        [loop] for (uint z=0; z<step; ++z)
        {
            uint top=0;
            [loop] for (uint y=0; y<step; ++y)
            {
                uint id=Center(base+uint3(x,y,z));
                if (id==9 || id==6) preserve=true;
                if (id) { top=id; ++occupied; }
            }
            if (base.y+step<16)
                if (Center(base+uint3(x,step,z))==6) preserve=true;
            ++tops[top];
        }
    uint winner=1;
    [unroll] for (uint id=2; id<=Materials; ++id)
        if (tops[id]>tops[winner]) winner=id;
    uint coarse=2*occupied<step*step*step ? 0 : winner;
    scratch.Store(CoarseAddress(tid),preserve ? 256 : coarse);
}

uint RenderBlock(uint3 p)
{
    uint id=Center(p);
    [branch] if (lodLevel && all(p>0) && all(p<15))
    {
        uint coarse=scratch.Load(CoarseAddress(p>>lodLevel));
        if (coarse!=256 && coarse!=id)
        {
            bool wet=Center(p+uint3(1,0,0))==9 || Center(p-uint3(1,0,0))==9 ||
                     Center(p+uint3(0,1,0))==9 || Center(p-uint3(0,1,0))==9 ||
                     Center(p+uint3(0,0,1))==9 || Center(p-uint3(0,0,1))==9;
            if (!wet) id=coarse;
        }
    }
    return id;
}

uint PaddedBlock(uint index)
{
    int3 p=int3(index/324,(index/18)%18,index%18)-1;
    bool3 border=(p<0) | (p>=16);
    int edges=int(border.x)+int(border.y)+int(border.z);
    uint id=0;
    [branch] if (edges==0) id=RenderBlock(uint3(p));
    else if (edges==1)
    {
        int face=border.x ? (p.x<0 ? 0 : 1) : border.y ? (p.y<0 ? 2 : 3) : (p.z<0 ? 4 : 5);
        int2 uv=border.x ? p.yz : border.y ? p.xz : p.xy;
        uint at=(face*16+uv.x)*16+uv.y;
        id=(sides.Load(at & ~3u)>>((at&3)*8))&255;
    }
    return id;
}

[numthreads(64,1,1)]
void PackHalo(uint3 tid : SV_DispatchThreadID)
{
    uint at=tid.x*4;
    if (at>=18*18*18) return;
    uint word=0;
    [loop] for (uint i=0; i<4; ++i) word|=PaddedBlock(at+i)<<(i*8);
    mesh.Store(header+64+at,word);
}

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
    uint word = mesh.Load(header + 64 + (index & ~3u));
    return (word >> ((index & 3) * 8)) & 255;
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

    for (uint r = i; r < Materials * 16; r += 256) rows[r] = 0;
    GroupMemoryBarrierWithGroupSync();
    if (type) InterlockedOr(rows[(type - 1) * 16 + v], 1u << u);
    GroupMemoryBarrierWithGroupSync();

    if (!mergeFaces)
    {
        // A cell's rank in its mask is stable across thread schedules.
        if (type) {
            uint base = (type-1)*16;
            uint slot = countbits(rows[base+v] & ((1u << u)-1));
            [loop] for (uint j=0; j<v; ++j) slot += countbits(rows[base+j]);
            uint part = ((face * 16 + slice) * Materials + type-1) * PartitionBytes;
            scratch.Store(part + (slot+1)*4, PackQuad(face,slice,u,v,1,1,Layer(type,face)));
        }
        if (i < Materials) {
            uint size = 0;
            [unroll] for (uint j=0; j<16; ++j) size += countbits(rows[i*16+j]);
            scratch.Store(((face * 16 + slice) * Materials + i) * PartitionBytes, size);
        }
        return;
    }

    // A single owner per material preserves the greedy dependencies.
    if (i < Materials) MergeRows(face, slice, i);
}

// Equal depth at a shared edge makes draw order observable in the normal
// buffer. Compact partitions in CPU Binary Greedy order.
// One lane per oriented slice, independent of the number of materials.
groupshared uint3 ends[Slices];

uint3 PassMask(uint material)
{
    uint surface = Info(material+1) >> 24;
    return uint3(surface == 1, surface == 2, surface == 3);
}

[numthreads(Slices, 1, 1)]
void Finish(uint i : SV_GroupIndex)
{
    uint address = i * Materials * PartitionBytes;
    uint3 count = 0;
    [loop] for (uint m = 0; m < Materials; ++m)
        count += PassMask(m) * scratch.Load(address + m * PartitionBytes);
    // Inclusive prefix sum. Read the previous step before any lane writes.
    ends[i] = count;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint step = 1; step < Slices; step *= 2)
    {
        // SM5 can evaluate both branches, so keep the index in range.
        uint3 prior = i >= step ? ends[max(i, step) - step] : 0;
        GroupMemoryBarrierWithGroupSync();
        ends[i] += prior;
        GroupMemoryBarrierWithGroupSync();
    }

    uint3 totals = ends[Slices-1];
    uint total = totals.x + totals.y + totals.z;
    uint3 start = uint3(0, totals.x, totals.x + totals.y);
    // Fail the complete version, including every individual draw.
    if (i < 3)
        mesh.Store4(header + i*16, uint4(6, total > capacity ? 0 : totals[i], 0, 0));
    if (i == 0) mesh.Store2(header + 48, uint2(total, total > capacity ? 1 : 0));
    if (total > capacity) return;

    uint3 first = start + ends[i] - count;
    [loop] for (uint material = 0; material < Materials; ++material)
    {
        uint part = address + material * PartitionBytes;
        uint size = scratch.Load(part);
        uint passIndex = (Info(material+1) >> 24)-1;
        [loop] for (uint q = 0; q < size; ++q)
            mesh.Store((first[passIndex] + q) * 4, scratch.Load(part + (q + 1) * 4));
        first += PassMask(material) * size;
    }
}
