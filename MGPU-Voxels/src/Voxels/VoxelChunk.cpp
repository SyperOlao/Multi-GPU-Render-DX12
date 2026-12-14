//
// Created by SyperOlao on 14.12.2026.
//
#include <cassert>

#include "VoxelChunk.h"

namespace Voxels {
    bool VoxelChunk::Contains(const int x, const int y, const int z) {
        return x >= 0 && x < Size &&
               y >= 0 && y < Size &&
               z >= 0 && z < Size;
    }

    bool VoxelChunk::IsSolid(const int x, const int y, const int z) const {
        return Contains(x, y, z) && cells[x][y][z] != 0;
    }

    void VoxelChunk::SetSolid(int const x, const int y, const int z, const bool solid) {
        assert(Contains(x, y, z));
        if (!Contains(x, y, z)) return;
        cells[x][y][z] = solid ? 1 : 0;
    }
}
