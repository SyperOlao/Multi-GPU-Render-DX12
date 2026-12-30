#include "ChunkLod.h"
#include <array>

namespace Voxels {
    VoxelChunk ChunkLod::Reduce(const VoxelChunk& source) const {
        if (!level || Invariant(source)) return source;
        constexpr int n = VoxelChunk::Size;
        const int step = 1 << level;
        VoxelChunk::Cells cells;
        for (int x=0;x<n;++x) for (int y=0;y<n;++y) for (int z=0;z<n;++z)
            cells[CellIndex({x,y,z})] = source.GetBlock(x,y,z);

        for (int x=0;x<n;x+=step) for (int y=0;y<n;y+=step) for (int z=0;z<n;z+=step) {
            if (y<firstY || y+step>endY || (detailed & DetailBit(CellIndex({x,y,z})))) continue;
            // Majority occupancy, then the most common exposed material. Ties
            // prefer solid and the lower persistent ID, independent of load order.
            int occupied=0;
            bool preserve=false;
            std::array<int,BlockCount> tops{};
            for (int i=x;i<x+step;++i) for (int k=z;k<z+step;++k) {
                auto top=BlockType::Air;
                for (int j=y;j<y+step;++j) {
                    const auto t=cells[CellIndex({i,j,k})];
                    preserve |= t==BlockType::Water || t==BlockType::Wood;
                    if (t!=BlockType::Air) { top=t; ++occupied; }
                }
                // Keep the ground in direct contact with thin tree trunks.
                if (y+step<n && source.GetBlock(i,y+step,k)==BlockType::Wood) preserve=true;
                ++tops[unsigned(top)];
            }
            // Never round a waterline to a multiple of the voxel size.
            if (preserve || !occupied) continue;
            const auto winner=std::max_element(tops.begin()+1,tops.end());
            const auto type=2*occupied<step*step*step ? BlockType::Air : BlockType(winner-tops.begin());
            // Leave all six exterior layers on the common unit lattice. The
            // ordinary visibility masks emit the risers between the coarse core
            // and this collar. Adjacent chunks can swap meshes independently.
            for (int i=std::max(x,1);i<std::min(x+step,n-1);++i)
                for (int j=std::max(y,1);j<std::min(y+step,n-1);++j)
                    for (int k=std::max(z,1);k<std::min(z+step,n-1);++k)
                    {
                        // A dry coarse cell can still border a lake. Retain the
                        // exact solid/air interface on the dry side as well.
                        if (source.HasWater() && (source.GetBlock(i-1,j,k)==BlockType::Water ||
                            source.GetBlock(i+1,j,k)==BlockType::Water || source.GetBlock(i,j-1,k)==BlockType::Water ||
                            source.GetBlock(i,j+1,k)==BlockType::Water || source.GetBlock(i,j,k-1)==BlockType::Water ||
                            source.GetBlock(i,j,k+1)==BlockType::Water)) continue;
                        cells[CellIndex({i,j,k})]=type;
                    }
        }
        return VoxelChunk::Pack(cells);
    }
}
