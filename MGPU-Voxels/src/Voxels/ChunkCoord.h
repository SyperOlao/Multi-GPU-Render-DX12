//
// Created by SyperOlao on 17.12.2026.
//
#pragma once
#include "VoxelChunk.h"
#include <tuple>
#ifndef MGPU_VOXELS_CHUNKCOORD_H
#define MGPU_VOXELS_CHUNKCOORD_H
namespace Voxels {
    struct Cell {
        int x, y, z;
    };
    struct ChunkCoord {
        int x, y, z;

        bool operator==(const ChunkCoord& b) const {
            return x == b.x && y == b.y && z == b.z;
        }

        bool operator<(const ChunkCoord& b) const {
            return std::tie(x, y, z) < std::tie(b.x, b.y, b.z);
        }
    };
    struct BlockAddress {
        ChunkCoord chunk;
        Cell local;
    };

    inline int ChunkIndex(const int p) {
        constexpr int n = VoxelChunk::Size;
        const int q = p / n;
        return p % n < 0 ? q - 1 : q;
    }

    inline Cell FirstCell(const ChunkCoord c) {
        constexpr int n = VoxelChunk::Size;
        return {c.x * n, c.y * n, c.z * n};
    }

    inline BlockAddress Locate(const Cell global) {
        const ChunkCoord c{ChunkIndex(global.x), ChunkIndex(global.y),
                           ChunkIndex(global.z)};
        const Cell base = FirstCell(c);
        return {c, {global.x - base.x, global.y - base.y, global.z - base.z}};
    }
}
#endif //MGPU_VOXELS_CHUNKCOORD_H
