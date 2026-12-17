//
// Created by SyperOlao on 17.12.2026.
//
#pragma once
#include "ChunkCoord.h"
#include "ChunkNeighbors.h"
#include <map>
#ifndef MGPU_VOXELS_VOXELWORLD_H
#define MGPU_VOXELS_VOXELWORLD_H

namespace Voxels {
    struct ChunkState {
        VoxelChunk blocks;
        bool dirty = true;
    };

    class VoxelWorld {
    public:
        VoxelWorld(ChunkCoord first, ChunkCoord last);

        [[nodiscard]] Cell MinCell() const;

        [[nodiscard]] Cell EndCell() const;

        [[nodiscard]] bool IsSolid(Cell global) const;

        bool SetBlock(Cell global, bool solid);

        ChunkNeighbors Neighbors(ChunkCoord c) const;

        [[nodiscard]] const std::map<ChunkCoord, ChunkState> &Chunks() const { return chunks_; }

        void MarkAllDirty();

        void MarkMeshQueued(ChunkCoord c);

    private:
        [[nodiscard]] const VoxelChunk *Find(ChunkCoord c) const;

        void MarkDirty(ChunkCoord c);

        ChunkCoord first_, last_;
        std::map<ChunkCoord, ChunkState> chunks_;
    };
}


#endif //MGPU_VOXELS_VOXELWORLD_H
