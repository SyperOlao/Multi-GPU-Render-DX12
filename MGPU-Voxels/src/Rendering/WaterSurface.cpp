#include "WaterSurface.h"
#include "Voxels/VoxelWorld.h"

namespace Voxels {
    std::vector<WaterFace> ShapeWater(const VoxelWorld& world, ChunkCoord c,
                                      const std::vector<unsigned>& faces) {
        // A shared corner always samples the same four global cells, including
        // diagonal chunks. A column connected to water above must meet its base.
        constexpr int n = VoxelChunk::Size;
        const auto base = FirstCell(c);
        std::uint8_t drops[n][n+1][n+1]{};
        for (int dx=-1; dx<=1; ++dx) for (int dz=-1; dz<=1; ++dz) {
            const ChunkCoord neighbor{c.x+dx,c.y,c.z+dz};
            const auto chunk = world.PartialWater().find(neighbor);
            if (chunk==world.PartialWater().end()) continue;
            for (const auto& [index,level] : chunk->second) {
                const Cell p = GlobalCell(neighbor,index);
                for (int x=p.x-base.x; x<=p.x-base.x+1; ++x)
                    for (int z=p.z-base.z; z<=p.z-base.z+1; ++z)
                        if (x>=0 && x<=n && z>=0 && z<=n) drops[p.y-base.y][x][z] = 255;
            }
        }
        const auto drop = [&](int x,int y,int z) -> unsigned {
            auto& cache = drops[y][x][z];
            if (cache!=255) return cache;
            return cache = static_cast<std::uint8_t>(world.WaterDrop({base.x+x,base.y+y,base.z+z}));
        };
        std::vector<WaterFace> result;
        result.reserve(faces.size());
        for (unsigned word : faces) {
            const unsigned face=(word>>20)&7, slice=(word>>8)&15;
            const int u=word&15, v=(word>>4)&15;
            const int width=((word>>12)&15)+1, height=((word>>16)&15)+1;
            const auto size = result.size();
            bool shaped = false;
            // Match the winding of VoxelQuad.hlsli. Only top edges of side
            // faces follow the surface. The bottom of a falling cell stays flat.
            if (face!=2) for (int j=v;j<v+height;++j) for (int i=u;i<u+width;++i) {
                unsigned d = 0;
                switch (face) {
                case 0: d = drop(slice,j,i+1)<<8 | drop(slice,j,i)<<16; break;
                case 1: d = drop(slice+1,j,i)<<8 | drop(slice+1,j,i+1)<<16; break;
                case 3: d = drop(i,slice,j) | drop(i,slice,j+1)<<8 |
                            drop(i+1,slice,j+1)<<16 | drop(i+1,slice,j)<<24; break;
                case 4: d = drop(i,j,slice)<<8 | drop(i+1,j,slice)<<16; break;
                case 5: d = drop(i+1,j,slice+1)<<16 | drop(i,j,slice+1)<<24; break;
                }
                result.push_back({(word&0xfff00f00u) | unsigned(i+j*16), d});
                shaped |= d!=0;
            }
            if (!shaped) {
                result.resize(size);
                result.push_back({word});
            }
        }
        return result;
    }
}
