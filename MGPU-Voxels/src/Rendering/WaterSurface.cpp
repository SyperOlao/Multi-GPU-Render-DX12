#include "WaterSurface.h"
#include "Voxels/VoxelWorld.h"
#include <algorithm>

namespace Voxels {
    void SortWater(std::vector<WaterDraw>& draws) {
        std::sort(draws.begin(),draws.end());
    }

    std::vector<WaterFace> ShapeWater(const VoxelWorld& world, ChunkCoord c,
                                      const std::vector<unsigned>& faces) {
        // A shared corner always samples the same four global cells, including
        // diagonal chunks. A column connected to water above must meet its base.
        constexpr int n = VoxelChunk::Size;
        if (faces.empty()) return {};
        const auto base = FirstCell(c);
        // Unpack fractional levels once, with a one-cell border. Even a
        // merged lake surface needs only 3x3 chunk lookups per layer.
        const VoxelChunk* blocks[2][3][3]{};
        std::uint8_t missing[n][n+2][n+2]{};
        std::uint8_t drops[n][n+1][n+1]{};
        bool fractional[n]{};
        for (int dx=-1; dx<=1; ++dx) for (int dz=-1; dz<=1; ++dz) {
            const ChunkCoord neighbor{c.x+dx,c.y,c.z+dz};
            const auto unpack = [&](const VoxelWorld::WaterLevels& layers) {
                const auto chunk = layers.find(neighbor);
                if (chunk==layers.end()) return;
                for (const auto& [index,level] : chunk->second) {
                    if (level==VoxelWorld::FullWater) continue;
                    const Cell p = GlobalCell(neighbor,index);
                    const int u=p.x-base.x, v=p.z-base.z;
                    if (u < -1 || u>n || v < -1 || v>n) continue;
                    fractional[p.y-base.y]=true;
                    missing[p.y-base.y][u+1][v+1]=std::uint8_t(VoxelWorld::FullWater-level);
                    for (int x=p.x-base.x; x<=p.x-base.x+1; ++x)
                        for (int z=p.z-base.z; z<=p.z-base.z+1; ++z)
                            if (x>=0 && x<=n && z>=0 && z<=n) drops[p.y-base.y][x][z] = 255;
                }
            };
            unpack(world.Waterfalls());
            unpack(world.PartialWater());
        }
        // Most sides only need their own chunk. Fetch a neighboring palette
        // when a sloped corner actually crosses a border.
        const auto palette=[&](int i,int dy,int j) {
            auto& cached=blocks[dy][i][j];
            if (!cached) cached=world.WaterBlocks({c.x+i-1,c.y+dy,c.z+j-1});
            return cached;
        };
        const auto drop = [&](int x,int y,int z) -> unsigned {
            auto& cache = drops[y][x][z];
            if (cache!=255) return cache;
            // Same rule as WaterDrop, with shared palettes and corner heights.
            unsigned total=0, count=0;
            for (int i=x;i<=x+1;++i) for (int j=z;j<=z+1;++j) {
                const int a=i+n-1, b=j+n-1;
                const auto* layer=palette(a/n,0,b/n);
                if (!layer || layer->GetBlock(a%n,y,b%n)!=BlockType::Water) continue;
                const auto* above=y==n-1 ? palette(a/n,1,b/n) : layer;
                if (above && above->GetBlock(a%n,(y+1)%n,b%n)==BlockType::Water)
                    return cache=0;
                total+=missing[y][i][j];
                ++count;
            }
            return cache=std::uint8_t(count ? 128*total/(VoxelWorld::FullWater*count) : 0);
        };
        std::vector<WaterFace> result;
        result.reserve(faces.size());
        for (unsigned word : faces) {
            const unsigned face=(word>>20)&7, slice=(word>>8)&15;
            const int u=word&15, v=(word>>4)&15;
            const int width=((word>>12)&15)+1, height=((word>>16)&15)+1;
            if (face==2 || (face==3 && !fractional[slice])) {
                result.push_back({word});
                continue;
            }
            // Match the winding of VoxelQuad.hlsli. Only top edges of side
            // faces follow the surface. The bottom of a falling cell stays flat.
            // A sloped lip should not split the entire vertical sheet.
            int flatStart=v;
            const auto flushFlat=[&](int end) {
                if (end>flatStart)
                    result.push_back({(word&~0xf00f0u) | unsigned(flatStart<<4) | unsigned((end-flatStart-1)<<16)});
            };
            for (int j=v;j<v+height;++j) {
                if (face!=3 && !fractional[j]) continue;
                unsigned row[n];
                bool shaped=false;
                for (int i=u;i<u+width;++i) {
                    unsigned d=0;
                    switch (face) {
                    case 0: d = drop(slice,j,i+1)<<8 | drop(slice,j,i)<<16; break;
                    case 1: d = drop(slice+1,j,i)<<8 | drop(slice+1,j,i+1)<<16; break;
                    case 3: d = drop(i,slice,j) | drop(i,slice,j+1)<<8 |
                                drop(i+1,slice,j+1)<<16 | drop(i+1,slice,j)<<24; break;
                    case 4: d = drop(i,j,slice)<<8 | drop(i+1,j,slice)<<16; break;
                    case 5: d = drop(i+1,j,slice+1)<<16 | drop(i,j,slice+1)<<24; break;
                    }
                    row[i]=d;
                    shaped |= d!=0;
                }
                if (!shaped) continue;
                flushFlat(j);
                for (int i=u;i<u+width;++i)
                    result.push_back({(word&0xfff00f00u) | unsigned(i+j*16),row[i]});
                flatStart=j+1;
            }
            flushFlat(v+height);
        }
        return result;
    }
}
