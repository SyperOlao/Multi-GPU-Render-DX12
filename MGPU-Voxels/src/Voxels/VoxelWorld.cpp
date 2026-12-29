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

        first_ = first;
        last_ = last;
        for (auto it = chunks_.begin(); it != chunks_.end();) {
            const auto c = it->first;
            if (c.x < first.x || c.x > last.x || c.y < first.y || c.y > last.y ||
                c.z < first.z || c.z > last.z) {
                it = chunks_.erase(it);
                MarkNeighbors(c);
            } else {
                ++it;
            }
        }
        // Remove queued work for evicted chunks before a coordinate can be reused.
        for (auto left = dirty_.size(); left > 0; --left) {
            const auto c = dirty_.front();
            dirty_.pop();
            if (Find(c)) dirty_.push(c);
        }
        std::vector<ChunkCoord> added;
        for (int x = first.x; x <= last.x; ++x)
            for (int y = first.y; y <= last.y; ++y)
                for (int z = first.z; z <= last.z; ++z) {
                    const ChunkCoord c{x, y, z};
                    if (!chunks_.try_emplace(c).second) continue;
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

        dirty_.push(c);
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
        // Repainting an opaque block cannot expose or hide a neighbor's face.
        if (previous != BlockType::Air && type != BlockType::Air)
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

    void VoxelWorld::MarkMeshQueued(const ChunkCoord c) {
        const auto head = NextDirty();
        if (!head || head->x != c.x || head->y != c.y || head->z != c.z)
            throw std::logic_error("Expected the first dirty chunk");

        chunks_.at(c).dirty = false;
        dirty_.pop();
    }
    std::optional<ChunkCoord> VoxelWorld::NextDirty() const {
        if (dirty_.empty()) {
            return std::nullopt;
        }
        return dirty_.front();
    }

}
