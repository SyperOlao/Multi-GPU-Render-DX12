//
// Created by SyperOlao on 17.12.2026.
//

#include "VoxelWorld.h"
#include <stdexcept>

namespace Voxels {
    VoxelWorld::VoxelWorld(ChunkCoord first, ChunkCoord last) {
        Resize(first, last);
    }

    std::vector<ChunkCoord> VoxelWorld::Resize(ChunkCoord first, ChunkCoord last) {
        if (first.x > last.x || first.y > last.y || first.z > last.z)
            throw std::invalid_argument("Invalid chunk range");

        blockedPrefix_ = 0;
        first_ = first;
        last_ = last;
        for (auto it = chunks_.begin(); it != chunks_.end();) {
            const auto c = it->first;
            if (!Bounds().Contains(c)) {
                it = chunks_.erase(it);
                MarkNeighbors(c);
            } else {
                ++it;
            }
        }
        // Remove queued work for evicted chunks before a coordinate can be reused.
        dirty_.erase(std::remove_if(dirty_.begin(), dirty_.end(),
            [&](ChunkCoord c) { return !Bounds().Contains(c); }), dirty_.end());
        std::vector<ChunkCoord> added;
        for (int x = first.x; x <= last.x; ++x)
            for (int y = first.y; y <= last.y; ++y)
                for (int z = first.z; z <= last.z; ++z) {
                    const ChunkCoord c{x, y, z};
                    auto [it, inserted] = chunks_.try_emplace(c);
                    if (!inserted) continue;
                    it->second.generation = ++generation_;
                    MarkDirty(c);
                    added.push_back(c);
                }
        return added;
    }

    void VoxelWorld::MarkNeighbors(ChunkCoord c) {
        MarkDirty({c.x-1,c.y,c.z});
        MarkDirty({c.x+1,c.y,c.z});
        MarkDirty({c.x,c.y-1,c.z});
        MarkDirty({c.x,c.y+1,c.z});
        MarkDirty({c.x,c.y,c.z-1});
        MarkDirty({c.x,c.y,c.z+1});
    }

    void VoxelWorld::Replace(ChunkCoord c, VoxelChunk blocks) {
        auto& current = chunks_.at(c).blocks;
        if (current == blocks) return;
        current = std::move(blocks);
        MarkDirty(c);
        MarkNeighbors(c);
    }

    std::uint64_t VoxelWorld::Revision(ChunkCoord c) const {
        const auto it = chunks_.find(c);
        return it == chunks_.end() ? 0 : it->second.revision;
    }

    ChunkTicket VoxelWorld::Version(ChunkCoord c) const {
        const auto it = chunks_.find(c);
        if (it == chunks_.end()) return {c, worldId_, 0, 0};
        return {c, worldId_, it->second.generation, it->second.revision};
    }

    void VoxelWorld::BeginWorld() {
        blockedPrefix_ = 0;
        ++worldId_;
        for (auto& [c,state] : chunks_) {
            state.loading = false;
            MarkDirty(c);
        }
    }

    void VoxelWorld::PrioritizeEdit(Cell p) {
        blockedPrefix_ = 0;
        const auto [c, local] = Locate(p);
        const auto promote = [&](ChunkCoord selected) {
            const auto it = std::find(dirty_.begin(), dirty_.end(), selected);
            if (it != dirty_.end()) std::rotate(dirty_.begin(), it, it+1);
        };
        constexpr int edge = VoxelChunk::Size-1;
        if (!local.x || local.x == edge) promote({c.x+(local.x ? 1 : -1), c.y, c.z});
        if (!local.y || local.y == edge) promote({c.x, c.y+(local.y ? 1 : -1), c.z});
        if (!local.z || local.z == edge) promote({c.x, c.y, c.z+(local.z ? 1 : -1)});
        promote(c);
    }

    Cell VoxelWorld::MinCell() const {
        return FirstCell(first_);
    }

    Cell VoxelWorld::EndCell() const {
        return FirstCell({last_.x + 1, last_.y + 1, last_.z + 1});
    }

    const VoxelChunk *VoxelWorld::Find(ChunkCoord c) const {
        const auto it = chunks_.find(c);
        return it == chunks_.end() ? nullptr : &it->second.blocks;
    }

    BlockType VoxelWorld::GetBlock(const Cell global) const {
        const auto [c, p] = Locate(global);
        const auto *chunk = Find(c);
        return chunk ? chunk->GetBlock(p.x, p.y, p.z) : BlockType::Air;
    }

    void VoxelWorld::MarkDirty(const ChunkCoord c) {
        const auto it = chunks_.find(c);
        if (it == chunks_.end()) return;
        // A dirty neighbor also invalidates any running snapshot of this chunk.
        it->second.revision = ++revision_;
        if (it->second.dirty) return;

        dirty_.push_back(c);
        it->second.dirty = true;
        // Coalesced changes share the first enqueue time until this revision is scheduled.
        using Clock = std::chrono::steady_clock;
        it->second.dirtySince = trackDirtyTime_ ? Clock::now() : Clock::time_point{};
    }

    bool VoxelWorld::SetBlock(const Cell global, const BlockType type) {
        const auto [c, p] = Locate(global);
        const auto it = chunks_.find(c);
        if (it == chunks_.end()) {
            return false;
        }

        auto &blocks = it->second.blocks;
        const auto previous = blocks.GetBlock(p.x, p.y, p.z);
        if (!blocks.SetBlock(p.x, p.y, p.z, type))
            return false;

        MarkDirty(c);
        // Only a change of surface class can change a neighbor's face.
        if (Definition(previous).surface == Definition(type).surface)
            return true;

        constexpr int edge = VoxelChunk::Size - 1;
        if (p.x == 0) MarkDirty({c.x - 1, c.y, c.z});
        if (p.x == edge) MarkDirty({c.x + 1, c.y, c.z});
        if (p.y == 0) MarkDirty({c.x, c.y - 1, c.z});
        if (p.y == edge) MarkDirty({c.x, c.y + 1, c.z});
        if (p.z == 0) MarkDirty({c.x, c.y, c.z - 1});
        if (p.z == edge) MarkDirty({c.x, c.y, c.z + 1});
        return true;
    }

    ChunkNeighbors VoxelWorld::Neighbors(const ChunkCoord c) const {
        ChunkNeighbors result{chunks_.at(c).blocks};
        result.minusX = Find({c.x - 1, c.y, c.z});
        result.plusX = Find({c.x + 1, c.y, c.z});
        result.minusY = Find({c.x, c.y - 1, c.z});
        result.plusY = Find({c.x, c.y + 1, c.z});
        result.minusZ = Find({c.x, c.y, c.z - 1});
        result.plusZ = Find({c.x, c.y, c.z + 1});
        return result;
    }

    void VoxelWorld::MarkAllDirty() {
        for (const auto &pair: chunks_) {
            MarkDirty(pair.first);
        }
    }

    bool VoxelWorld::CanMesh(ChunkCoord c) const {
        // A missing neighbor is a display edge. An incoming neighbor has unknown faces.
        const auto ready = [&](ChunkCoord p) {
            const auto it = chunks_.find(p);
            return it == chunks_.end() || !it->second.loading;
        };
        return ready(c) && ready({c.x-1,c.y,c.z}) && ready({c.x+1,c.y,c.z}) &&
               ready({c.x,c.y-1,c.z}) && ready({c.x,c.y+1,c.z}) &&
               ready({c.x,c.y,c.z-1}) && ready({c.x,c.y,c.z+1});
    }

    void VoxelWorld::MarkMeshQueued(const ChunkCoord c) {
        const auto next = NextDirty();
        if (!next || !(*next == c))
            throw std::logic_error("Expected the first dirty chunk");

        chunks_.at(c).dirty = false;
        dirty_.erase(dirty_.begin() + blockedPrefix_);
    }
    std::optional<ChunkCoord> VoxelWorld::NextDirty() const {
        while (blockedPrefix_ < dirty_.size()) {
            const auto c = dirty_[blockedPrefix_];
            if (CanMesh(c)) return c;
            ++blockedPrefix_;
        }
        return std::nullopt;
    }

}
