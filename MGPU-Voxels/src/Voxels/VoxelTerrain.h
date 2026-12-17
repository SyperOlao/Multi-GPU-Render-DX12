//
// Created by SyperOlao on 17.12.2026.
//

#ifndef MGPU_VOXELS_VOXELTERRAIN_H
#define MGPU_VOXELS_VOXELTERRAIN_H
#pragma once
#include "VoxelWorld.h"
#include <cstdint>

namespace Voxels {
    class VoxelTerrain {
    public:
        static constexpr std::uint32_t DefaultSeed = 17u;

        [[nodiscard]] static int Height(int x, int z, std::uint32_t seed);
        static void FillChunk(VoxelWorld& world, ChunkCoord c, std::uint32_t seed);
        static void Fill(VoxelWorld& world, std::uint32_t seed = DefaultSeed);
    };
}


#endif //MGPU_VOXELS_VOXELTERRAIN_H