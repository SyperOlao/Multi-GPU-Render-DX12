//
// Created by SyperOlao on 17.12.2026.
//
#pragma once
#include "ChunkLod.h"
#include "ChunkNeighbors.h"
#include <algorithm>
#include <map>
#include <memory>
#include <chrono>
#include <optional>
#include <deque>
#include <vector>
#ifndef MGPU_VOXELS_VOXELWORLD_H
#define MGPU_VOXELS_VOXELWORLD_H

namespace Voxels {
    struct GpuBlocks;
    struct ChunkState {
        VoxelChunk blocks;
        std::shared_ptr<const GpuBlocks> generated;
        ChunkLod lod;
        bool dirty = false, lodOnly = false;
        std::chrono::steady_clock::time_point dirtySince{};
        std::uint64_t revision = 0;
        std::uint64_t generation = 0;
        bool loading = false;
        // A backend change refreshes an already published chunk. Continue
        // picking its old IDs while new mesh scheduling is held back.
        bool refreshing = false;
        bool Readable() const { return !loading || refreshing; }
    };

    class VoxelWorld {
    public:
        VoxelWorld(ChunkCoord first, ChunkCoord last);
        // Read-only collision region for weather. Omit the meshing queue.
        VoxelWorld(const VoxelWorld& source, ChunkWindow region);

        [[nodiscard]] Cell MinCell() const;

        [[nodiscard]] Cell EndCell() const;

        // Springs occupy air without becoming saved edits or feeding the finite-volume solver.
        [[nodiscard]] BlockType BaseBlock(Cell global) const;
        [[nodiscard]] BlockType GetBlock(Cell global) const;

        [[nodiscard]] bool IsSolid(Cell global) const { return GetBlock(global) != BlockType::Air; }

        // Generated water is full. Only partially filled cells need extra storage.
        static constexpr int FullWater = 32;
        using WaterLevels = std::map<ChunkCoord,std::map<int,std::uint8_t>>;
        const WaterLevels& PartialWater() const { return levels_; }
        const WaterLevels& Waterfalls() const { return falls_; }
        // Each entry replaces one chunk. An empty entry drains that chunk.
        void UpdateWaterfalls(WaterLevels patches, std::vector<Cell>* changed);
        const VoxelChunk* WaterBlocks(ChunkCoord c) const;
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

        [[nodiscard]] ChunkNeighbors Neighbors(ChunkCoord c, bool includeFalls = false) const;
        ChunkNeighbors MeshNeighbors(ChunkCoord c, VoxelChunk& scratch, bool includeFalls = false) const;
        void SetDetailMask(ChunkCoord c, std::uint64_t mask);
        const std::array<unsigned,3>& LodCounts() const { return lodCounts_; }
        void SelectLods(ChunkCoord camera, int maxLevel, int minY, int maxY);
        void RetryMesh(ChunkCoord c) { MarkDirty(c); }
        bool EdgesReady(ChunkCoord c) const { return Bounds().Contains(c) && CanMesh(c); }

        [[nodiscard]] const std::map<ChunkCoord, ChunkState> &Chunks() const { return chunks_; }

        // Leave unchanged chunks resident. Return empty new chunks for the generator.
        std::vector<ChunkCoord> Resize(ChunkCoord first, ChunkCoord last);
        ChunkWindow Bounds() const { return {first_, last_}; }
        template<class Compare>
        void Prioritize(Compare before) {
            std::sort(dirty_.begin(), dirty_.end(), before);
            blockedPrefix_ = 0;
        }
        void Replace(ChunkCoord c, VoxelChunk blocks, std::shared_ptr<const GpuBlocks> generated = {});
        [[nodiscard]] std::uint64_t Revision(ChunkCoord c) const;
        [[nodiscard]] ChunkTicket Version(ChunkCoord c) const;
        [[nodiscard]] std::uint64_t WorldId() const { return worldId_; }
        void BeginWorld();
        void SetLoading(ChunkCoord c, bool loading, bool refreshing = false) {
            auto& state = chunks_.at(c);
            state.loading = loading;
            state.refreshing = refreshing;
            // Keep the readable palette and displayed mesh. Old in-flight
            // builds retain their own reference to the GPU slice.
            if (loading) state.generated.reset();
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

        int FallLevel(Cell global) const;
        bool WriteBlock(Cell global, BlockType type, int level, bool flow);
        void MarkDirty(ChunkCoord c, bool lodOnly=false);
        void MarkNeighbors(ChunkCoord c);
        bool CanMesh(ChunkCoord c) const;
        std::uint64_t worldId_ = 1, generation_ = 0;
        std::uint64_t revision_ = 0;

        ChunkCoord first_{}, last_{};
        std::map<ChunkCoord, ChunkState> chunks_;
        WaterLevels levels_, falls_;
        // Combined palettes are only needed when rebuilding transparent faces.
        mutable std::map<ChunkCoord,VoxelChunk> wetBlocks_;
        std::array<unsigned,3> lodCounts_{};
        bool keepSides_ = false;
        std::map<ChunkCoord,VoxelChunk> borders_;
        std::deque<ChunkCoord> dirty_;
        // The skipped prefix cannot become ready until loading, bounds or queue order changes.
        mutable std::size_t blockedPrefix_ = 0;
        bool trackDirtyTime_ = false;
    };
}


#endif //MGPU_VOXELS_VOXELWORLD_H
