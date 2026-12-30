//
// Created by SyperOlao on 17.12.2026.
//
#pragma once
#include "VoxelChunk.h"
#include <SimpleMath.h>
#include <optional>
#include "ChunkCoord.h"
#include "VoxelWorld.h"
#include "WorldSettings.h"

#ifndef MGPU_VOXELS_VOXELRAYCAST_H
#define MGPU_VOXELS_VOXELRAYCAST_H

namespace Voxels {
    enum class WaterPick { Surface, Through };

    struct VoxelHit {
        Cell block{};
        std::optional<Cell> placement;
    };

    struct MotionHit {
        Cell cell;
        BlockType type;
        float fraction;
    };
    // Trace [start, start+delta] in render space. Unknown chunks stop motion.
    std::optional<MotionHit> TraceMotion(const VoxelWorld& world, Cell renderOrigin,
        const DirectX::SimpleMath::Vector3& start, const DirectX::SimpleMath::Vector3& delta);

    std::optional<VoxelHit> Raycast(const VoxelWorld &world,
                                    const DirectX::SimpleMath::Vector3 &origin,
                                    const DirectX::SimpleMath::Vector3 &direction,
                                    Cell renderOrigin = {}, const WorldSettings* limits = nullptr,
                                    WaterPick water = WaterPick::Surface);

    std::optional<VoxelHit> Raycast(
        const VoxelChunk &chunk,
        const DirectX::SimpleMath::Vector3 &origin,
        const DirectX::SimpleMath::Vector3 &direction);
}


#endif //MGPU_VOXELS_VOXELRAYCAST_H
