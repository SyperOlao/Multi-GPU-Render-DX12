//
// Created by SyperOlao on 17.12.2026.
//
#pragma once
#include "VoxelChunk.h"
#include <SimpleMath.h>
#include <optional>
#include "ChunkCoord.h"
#include "VoxelWorld.h"

#ifndef MGPU_VOXELS_VOXELRAYCAST_H
#define MGPU_VOXELS_VOXELRAYCAST_H

namespace Voxels {
    struct VoxelHit {
        Cell block{};
        std::optional<Cell> placement;
    };

     std::optional<VoxelHit> Raycast(const VoxelWorld &world,
                                           const DirectX::SimpleMath::Vector3 &origin,
                                           const DirectX::SimpleMath::Vector3 &direction);

    std::optional<VoxelHit> Raycast(
        const VoxelChunk &chunk,
        const DirectX::SimpleMath::Vector3 &origin,
        const DirectX::SimpleMath::Vector3 &direction);
}


#endif //MGPU_VOXELS_VOXELRAYCAST_H
