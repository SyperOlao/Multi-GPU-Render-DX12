//
// Created by SyperOlao on 17.12.2026.
//

#ifndef MGPU_VOXELS_VOXELTERRAIN_H
#define MGPU_VOXELS_VOXELTERRAIN_H
#pragma once
#include "VoxelWorld.h"
#include "WorldSettings.h"
#include "SurfaceTile.h"
#include <cstdint>
#include <memory>

namespace Voxels {
    class VoxelTerrain {
    public:
        static constexpr std::uint32_t DefaultSeed = WorldSettings{}.seed;

        // Height is one above the ground, before plants and player edits.
        [[nodiscard]] static int Height(int x, int z, const WorldSettings& settings);
        [[nodiscard]] static SurfaceColumn Column(int x, int z, const WorldSettings& settings);
        [[nodiscard]] static SurfaceTile Columns(ChunkCoord c, const WorldSettings& settings);
        [[nodiscard]] static VoxelChunk::Cells GenerateChunk(ChunkCoord c, const WorldSettings& settings,
                                                            std::shared_ptr<const SurfaceTile>& tile);
        [[nodiscard]] static VoxelChunk::Cells Generate(ChunkCoord c, const WorldSettings& settings);
        static void FillChunk(VoxelWorld& world, ChunkCoord c, const WorldSettings& settings);
        static void Fill(VoxelWorld& world, const WorldSettings& settings = {});

        static int Height(int x, int z, std::uint32_t seed) { return Height(x, z, WorldSettings{seed}); }
        static void Fill(VoxelWorld& world, std::uint32_t seed) { Fill(world, WorldSettings{seed}); }
        static void FillChunk(VoxelWorld& world, ChunkCoord c, std::uint32_t seed) {
            FillChunk(world, c, WorldSettings{seed});
        }
    };
}


#endif //MGPU_VOXELS_VOXELTERRAIN_H
