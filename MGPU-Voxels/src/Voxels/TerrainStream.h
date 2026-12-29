#pragma once
#include "VoxelTerrain.h"

namespace Voxels {
    // Only manual changes survive eviction, not whole chunks or meshes.
    class TerrainStream {
    public:
        bool Edit(VoxelWorld& world, Cell p, BlockType type) {
            if (!world.SetBlock(p, type)) return false;
            const auto [c, local] = Locate(p);
            edits_[c][{local.x, local.y, local.z}] = type;
            return true;
        }

        void ClearEdits() { edits_.clear(); }

        void Move(VoxelWorld& world, ChunkCoord first, ChunkCoord last) const {
            for (const auto c : world.Resize(first, last)) {
                VoxelTerrain::FillChunk(world, c, VoxelTerrain::DefaultSeed);
                const auto it = edits_.find(c);
                if (it == edits_.end()) continue;
                const auto base = FirstCell(c);
                for (const auto& [p, type] : it->second)
                    world.SetBlock({base.x + p[0], base.y + p[1], base.z + p[2]}, type);
            }
        }

    private:
        std::map<ChunkCoord, std::map<std::array<int, 3>, BlockType>> edits_;
    };
}
