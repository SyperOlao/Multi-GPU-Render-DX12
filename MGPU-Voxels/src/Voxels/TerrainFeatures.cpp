#include "TerrainFeatures.h"
#include "VoxelTerrain.h"
#include <algorithm>
#include <climits>
#include <cstdlib>

namespace Voxels::TerrainFeatures {
    namespace {
        constexpr int Side = VoxelChunk::Size;
        constexpr int PlantSpan = 6, MaxRadius = 3;
        constexpr int VeinSpan = 12, MaxHalfLength = 5, VeinReach = MaxHalfLength+1;

        // A region owns one candidate. Its ID is (domain, rx, ry, rz), independent
        // of the hash. Visiting IDs in ascending order breaks ties in every chunk.
        int Region(std::int64_t p, int span) {
            return static_cast<int>(p/span - (p%span < 0));
        }

        struct Range { int first, last; };
        Range Regions(int first, int span, int reach) {
            return {Region(std::int64_t(first)-reach,span),
                    Region(std::int64_t(first)+Side-1+reach,span)};
        }

        // Subtract in 64 bits before narrowing, even at the edge of the world.
        int Offset(int region, int span, int first) {
            return static_cast<int>(std::int64_t(region)*span-first);
        }

        bool Inside(int v) { return v >= 0 && v < Side; }

        // All coordinates below are relative to the target chunk. A trunk has
        // priority over a neighboring crown. A leaf never replaces terrain.
        struct PlantWriter {
            Cell base;
            const SurfaceTile& tile;
            VoxelChunk::Cells& cells;

            void Put(int x, int y, int z, BlockType type) {
                if (!Inside(x) || !Inside(y) || !Inside(z) || base.y+y <= tile.At(x,z).y) return;
                auto& cell = cells[(x*Side+y)*Side+z];
                if (cell == BlockType::Air || (type == BlockType::Wood && cell == BlockType::Leaves))
                    cell = type;
            }

            void Crown(int x, int y, int z, int radius, int extra) {
                for (int dx=-radius; dx<=radius; ++dx)
                    for (int dz=-radius; dz<=radius; ++dz)
                        if (dx*dx+dz*dz <= radius*radius+extra)
                            Put(x+dx,y,z+dz,BlockType::Leaves);
            }

            void Plant(const PlantSite& site) {
                const auto [x,y,z,trunk,pine,extra] = site;
                const int height = trunk+2;
                for (int h=1; h<=trunk; ++h) Put(x,y+h,z,BlockType::Wood);
                if (!trunk) {
                    Crown(x,y+1,z,1,extra);
                    Put(x,y+2,z,BlockType::Leaves);
                } else if (pine) {
                    // Whorls narrow from the lower branches to the leader.
                    constexpr int radii[]{MaxRadius,2,2,1,1,1};
                    int h = trunk-4;
                    for (const int radius : radii) Crown(x,y+h++,z,radius,0);
                    Put(x,y+height,z,BlockType::Leaves);
                } else {
                    const int radius = 2+extra;
                    Crown(x,y+trunk-1,z,radius-1,1);
                    Crown(x,y+trunk,z,radius,1);
                    Crown(x,y+trunk+1,z,radius-1,1);
                    Crown(x,y+height,z,1,0);
                }
            }
        };
    }

    void PlaceOre(Cell base, const SurfaceTile& tile, VoxelChunk::Cells& cells) {
        const auto& w = tile.world;
        constexpr int minDepth = 4;
        if (base.y+Side-1 <= w.minY || base.y > w.seaLevel+w.amplitude-minDepth) return;
        const auto xs = Regions(base.x,VeinSpan,VeinReach);
        const auto ys = Regions(base.y,VeinSpan,VeinReach);
        const auto zs = Regions(base.z,VeinSpan,VeinReach);
        const auto deposit = [&](int x, int y, int z) {
            if (!Inside(x) || !Inside(y) || !Inside(z)) return;
            auto& cell = cells[(x*Side+y)*Side+z];
            if (cell == BlockType::Stone && base.y+y > w.minY && tile.At(x,z).y-(base.y+y) >= minDepth)
                cell = BlockType::Ore;
        };
        for (int rx=xs.first; rx<=xs.last; ++rx)
            for (int ry=ys.first; ry<=ys.last; ++ry)
                for (int rz=zs.first; rz<=zs.last; ++rz) {
                    const auto bits = w.Sample(NoiseDomain::Veins,rx,ry,rz);
                    if ((bits>>30) == 0) continue;
                    const int x = Offset(rx,VeinSpan,base.x)+int(bits%VeinSpan);
                    const int y = Offset(ry,VeinSpan,base.y)+int((bits>>5)%VeinSpan);
                    const int z = Offset(rz,VeinSpan,base.z)+int((bits>>10)%VeinSpan);
                    const int half = MaxHalfLength-int((bits>>15)%3);
                    const int axis = int((bits>>17)%3);
                    const int slope = int((bits>>20)%7)-3;
                    const int bend = (bits & (1u<<24)) ? 1 : -1;
                    // Sweep a one-block radius along a bent, inclined centerline.
                    for (int t=-half; t<=half; ++t) {
                        const int delta[3]{t,t*slope/4,bend*std::abs(t)/3};
                        const int i=x+delta[axis], j=y+delta[(axis+1)%3], k=z+delta[(axis+2)%3];
                        deposit(i,j,k);
                        for (int d : {-1,1}) {
                            deposit(i+d,j,k);
                            deposit(i,j+d,k);
                            deposit(i,j,k+d);
                        }
                    }
                }
    }

    std::vector<PlantSite> PlantSites(Cell base, const SurfaceTile& tile) {
        std::vector<PlantSite> sites;
        const auto& w = tile.world;
        if (base.y+Side-1 <= w.seaLevel || base.y > std::min(w.maxY,w.seaLevel+w.amplitude+MaxPlantHeight))
            return sites;
        const auto xs = Regions(base.x,PlantSpan,MaxRadius);
        const auto zs = Regions(base.z,PlantSpan,MaxRadius);
        const auto add = [&](int x, int z, const SurfaceColumn& ground, std::uint32_t bits) {
            if (ground.y <= w.seaLevel || ground.slope > 80 ||
                (ground.top != BlockType::Grass && ground.top != BlockType::Snow)) return;

            const int roll = static_cast<int>(bits%100);
            const bool forest = ground.biome == Biome::Forest;
            const bool mountain = ground.biome == Biome::SnowyMountains;
            const int treeChance = forest ? 72 : mountain ? 23 : 10;
            if (ground.biome == Biome::Desert || roll >= treeChance+(mountain ? 0 : 17)) return;

            const int y = ground.y-base.y;
            const bool bush = roll >= treeChance;
            const bool pine = mountain || (forest && (bits & 0x100u));
            const int trunk = bush ? 0 : (pine ? 6 : 4) + static_cast<int>((bits>>9)%3);
            const int height = trunk+2;
            if (ground.y+height > w.maxY || y+height < 0 || y+1 >= Side) return;
            sites.push_back({x,y,z,trunk,pine,int((bits>>12)&1)});
        };
        for (int rx=xs.first; rx<=xs.last; ++rx)
            for (int rz=zs.first; rz<=zs.last; ++rz) {
                const auto bits = w.Sample(NoiseDomain::Plants,rx,0,rz);
                // Leave one cell on either side of the region to separate roots.
                const int x = Offset(rx,PlantSpan,base.x)+1+int(bits&3);
                const int z = Offset(rz,PlantSpan,base.z)+1+int((bits>>2)&3);
                if (x < -MaxRadius || x >= Side+MaxRadius || z < -MaxRadius || z >= Side+MaxRadius) continue;
                if (Inside(x) && Inside(z)) {
                    add(x,z,tile.At(x,z),bits>>4);
                } else {
                    const auto wx = std::int64_t(base.x)+x, wz = std::int64_t(base.z)+z;
                    if (wx < INT_MIN || wx > INT_MAX || wz < INT_MIN || wz > INT_MAX) continue;
                    add(x,z,VoxelTerrain::Column(int(wx),int(wz),w),bits>>4);
                }
            }
        return sites;
    }

    void PlacePlants(Cell base, const SurfaceTile& tile, VoxelChunk::Cells& cells) {
        PlantWriter writer{base,tile,cells};
        for (const auto& site : PlantSites(base,tile)) writer.Plant(site);
    }
}
