//
// Created by SyperOlao on 17.12.2026.
//

#include "VoxelTerrain.h"

namespace {
    constexpr int Step = 10;

    struct Axis {
        int node;
        int offset;
    };

    Axis SplitAxis(int p) {
        int q = p / Step;
        int r = p % Step;
        if (r < 0) {
            --q;
            r += Step;
        }
        return {q, r};
    }

    int NodeHeight(const int ix, const int iz, const std::uint32_t speed) {
        std::uint32_t h = speed;
        h ^= static_cast<std::uint32_t>(ix) * 0x9e3779b9u;
        h ^= static_cast<std::uint32_t>(iz) * 0x85ebca6bu;
        h ^= h >> 16;
        h *= 0x7feb352du;
        h ^= h >> 15;
        h *= 0x846ca68bu;
        h ^= h >> 16;
        return 3 + static_cast<int>(h % 11u);
    }
}

namespace Voxels {
    int VoxelTerrain::Height(int x, int z, std::uint32_t seed) {
        const auto [ix, u] = SplitAxis(x);
        const auto [iz, v] = SplitAxis(z);

        const int h00 = NodeHeight(ix, iz, seed);
        const int h10 = NodeHeight(ix + 1, iz, seed);
        const int h01 = NodeHeight(ix, iz + 1, seed);
        const int h11 = NodeHeight(ix + 1, iz + 1, seed);

        const int row0 = h00 * (Step - u) + h10 * u;
        const int row1 = h01 * (Step - u) + h11 * u;
        const int total = row0 * (Step - v) + row1 * v;
        constexpr int scale = Step * Step;
        return (total + scale / 2) / scale;
    }

    void VoxelTerrain::FillChunk(VoxelWorld &world, ChunkCoord c, std::uint32_t seed) {
        constexpr int n = VoxelChunk::Size;
        const auto base = FirstCell(c);
        for (int lx = 0; lx < n; ++lx) {
            const int x = base.x + lx;
            for (int lz = 0; lz < n; ++lz) {
                const int z = base.z + lz;
                const int height = Height(x, z, seed);
                for (int ly = 0; ly < n; ++ly) {
                    const int y = base.y + ly;
                    world.SetBlock({x, y, z}, y >= 0 && y < height);
                }
            }
        }
    }
    void VoxelTerrain::Fill(VoxelWorld& world, std::uint32_t seed) {
        for (const auto& pair : world.Chunks())
            FillChunk(world, pair.first, seed);
    }
}
