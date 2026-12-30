//
// Created by SyperOlao on 17.12.2026.
//
#pragma once
#include "ChunkCoord.h"
#include "ChunkNeighbors.h"
#include <algorithm>
#include <map>
#include <chrono>
#include <optional>
#include <deque>
#include <vector>
#ifndef MGPU_VOXELS_VOXELWORLD_H
#define MGPU_VOXELS_VOXELWORLD_H

namespace Voxels {
    struct ChunkState {
        VoxelChunk blocks;
        bool dirty = false;
        std::chrono::steady_clock::time_point dirtySince{};
        std::uint64_t revision = 0;
        std::uint64_t generation = 0;
        bool loading = false;
    };

    class VoxelWorld {
    public:
        VoxelWorld(ChunkCoord first, ChunkCoord last);
        // Read-only collision region for weather. Omit the meshing queue.
        VoxelWorld(const VoxelWorld& source, ChunkWindow region);

        [[nodiscard]] Cell MinCell() const;

        [[nodiscard]] Cell EndCell() const;

        [[nodiscard]] BlockType GetBlock(Cell global) const;

        [[nodiscard]] bool IsSolid(Cell global) const { return GetBlock(global) != BlockType::Air; }

        // Generated water is full. Only partially filled cells need extra storage.
        static constexpr int FullWater = 32;
        using WaterLevels = std::map<ChunkCoord,std::map<int,std::uint8_t>>;
        const WaterLevels& PartialWater() const { return levels_; }
        int WaterLevel(Cell global) const;
        // Corner at (x-.5, z-.5). Drop uses 1/128 blocks, as in VoxelWater.hlsl.
        unsigned WaterDrop(Cell corner) const;
        double WaterHeight(Cell p, double u, double v) const;
        bool SetBlock(Cell global, BlockType type, int level = FullWater);
        // Simulation only swaps air and water. Both expose exactly the same solid faces.
        bool SetFlow(Cell global, int level);
        bool SetBlock(Cell global, bool solid) {
            return SetBlock(global, solid ? BlockType::Grass : BlockType::Air);
        }

        [[nodiscard]] ChunkNeighbors Neighbors(ChunkCoord c) const;

        [[nodiscard]] const std::map<ChunkCoord, ChunkState> &Chunks() const { return chunks_; }

        // Leave unchanged chunks resident. Return empty new chunks for the generator.
        std::vector<ChunkCoord> Resize(ChunkCoord first, ChunkCoord last);
        ChunkWindow Bounds() const { return {first_, last_}; }
        template<class Compare>
        void Prioritize(Compare before) {
            std::sort(dirty_.begin(), dirty_.end(), before);
            blockedPrefix_ = 0;
        }
        void Replace(ChunkCoord c, VoxelChunk blocks);
        [[nodiscard]] std::uint64_t Revision(ChunkCoord c) const;
        [[nodiscard]] ChunkTicket Version(ChunkCoord c) const;
        [[nodiscard]] std::uint64_t WorldId() const { return worldId_; }
        void BeginWorld();
        void SetLoading(ChunkCoord c, bool loading) {
            chunks_.at(c).loading = loading;
            blockedPrefix_ = 0;
        }
        void PrioritizeEdit(Cell p);
        void MarkAllDirty();
        // Keep outgoing horizontal occluders for the duration of a streaming
        // overlap. Sampling, editing and simulation still stop at Bounds().
        void KeepSideBorders(bool enabled);
        void TrackDirtyTime(bool enabled) { trackDirtyTime_ = enabled; }
        [[nodiscard]] std::optional<ChunkCoord> NextDirty() const;
        [[nodiscard]] std::size_t DirtyCount() const { return dirty_.size(); }
        void MarkMeshQueued(ChunkCoord c);

    private:
        [[nodiscard]] const VoxelChunk *Find(ChunkCoord c) const;

        bool WriteBlock(Cell global, BlockType type, int level, bool flow);
        void MarkDirty(ChunkCoord c);
        void MarkNeighbors(ChunkCoord c);
        bool CanMesh(ChunkCoord c) const;
        std::uint64_t worldId_ = 1, generation_ = 0;
        std::uint64_t revision_ = 0;

        ChunkCoord first_{}, last_{};
        std::map<ChunkCoord, ChunkState> chunks_;
        WaterLevels levels_;
        bool keepSides_ = false;
        std::map<ChunkCoord,VoxelChunk> borders_;
        std::deque<ChunkCoord> dirty_;
        // The skipped prefix cannot become ready until loading, bounds or queue order changes.
        mutable std::size_t blockedPrefix_ = 0;
        bool trackDirtyTime_ = false;
    };
}


#endif //MGPU_VOXELS_VOXELWORLD_H
