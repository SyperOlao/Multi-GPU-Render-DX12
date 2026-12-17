//
// Created by SyperOlao on 17.12.2026.
//

#include "VoxelWorld.h"
#include <stdexcept>

namespace Voxels {
    VoxelWorld::VoxelWorld(const ChunkCoord first, const ChunkCoord last) : first_(first), last_(last) {
        if (first.x > last.x || first.y > last.y || first.z > last.z) {
            throw std::invalid_argument("Invalid chunk range");
        }

        for (int x = first.x; x <= last.x; ++x) {
            for (int y = first.y; y <= last.y; ++y) {
                for (int z = first.z; z <= last.z; ++z) {
                    const ChunkCoord c{x, y, z};
                    chunks_.try_emplace(ChunkCoord{x, y, z});
                    MarkDirty(c);
                }
            }
        }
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

    bool VoxelWorld::IsSolid(const Cell global) const {
        const auto [c, p] = Locate(global);
        const auto *chunk = Find(c);
        return chunk && chunk->IsSolid(p.x, p.y, p.z);
    }

    void VoxelWorld::MarkDirty(const ChunkCoord c) {
        const auto it = chunks_.find(c);
        if (it == chunks_.end() || it->second.dirty) { return; }

        dirty_.push(c);
        it->second.dirty = true;
    }

    bool VoxelWorld::SetBlock(const Cell global, const bool solid) {
        const auto [c, p] = Locate(global);
        const auto it = chunks_.find(c);
        if (it == chunks_.end()) {
            return false;
        }

        auto &blocks = it->second.blocks;
        if (blocks.IsSolid(p.x, p.y, p.z) == solid)
            return false;

        blocks.SetSolid(p.x, p.y, p.z, solid);
        MarkDirty(c);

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
