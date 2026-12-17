//
// Created by SyperOlao on 17.12.2026.
//
#pragma once
#include "VoxelChunk.h"
#ifndef MGPU_VOXELS_CHUNKNEIGHBORS_H
#define MGPU_VOXELS_CHUNKNEIGHBORS_H


namespace Voxels {
    struct ChunkNeighbors {
        const VoxelChunk &center;
        const VoxelChunk *minusX = nullptr;
        const VoxelChunk *plusX = nullptr;
        const VoxelChunk *minusY = nullptr;
        const VoxelChunk *plusY = nullptr;
        const VoxelChunk *minusZ = nullptr;
        const VoxelChunk *plusZ = nullptr;


        [[nodiscard]] bool IsSolid(const int x, const int y, const int z) const {
            constexpr int n = VoxelChunk::Size;
            if (x == -1) return minusX && minusX->IsSolid(n - 1, y, z);
            if (x == n) return plusX && plusX->IsSolid(0, y, z);
            if (y == -1) return minusY && minusY->IsSolid(x, n - 1, z);
            if (y == n) return plusY && plusY->IsSolid(x, 0, z);
            if (z == -1) return minusZ && minusZ->IsSolid(x, y, n - 1);
            if (z == n) return plusZ && plusZ->IsSolid(x, y, 0);
            return center.IsSolid(x, y, z);
        }
    };
}
#endif //MGPU_VOXELS_CHUNKNEIGHBORS_H
