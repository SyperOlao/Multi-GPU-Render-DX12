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


        [[nodiscard]] BlockType GetBlock(int x, int y, int z) const {
            constexpr int n = VoxelChunk::Size;
            if (x == -1 && minusX) return minusX->GetBlock(n - 1, y, z);
            if (x == n && plusX) return plusX->GetBlock(0, y, z);
            if (y == -1 && minusY) return minusY->GetBlock(x, n - 1, z);
            if (y == n && plusY) return plusY->GetBlock(x, 0, z);
            if (z == -1 && minusZ) return minusZ->GetBlock(x, y, n - 1);
            if (z == n && plusZ) return plusZ->GetBlock(x, y, 0);
            return center.GetBlock(x, y, z);
        }

        [[nodiscard]] bool IsSolid(int x, int y, int z) const {
            return GetBlock(x, y, z) != BlockType::Air;
        }
    };
}
#endif //MGPU_VOXELS_CHUNKNEIGHBORS_H
