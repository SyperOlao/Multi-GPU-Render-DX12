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

        bool operator==(const Cell& other) const {
            return x == other.x && y == other.y && z == other.z;
        }
        bool operator<(const Cell& other) const {
            return x!=other.x ? x<other.x : y!=other.y ? y<other.y : z<other.z;
        }
    };
    struct ChunkCoord {
        int x, y, z;

        bool operator==(const ChunkCoord& b) const {
            return x == b.x && y == b.y && z == b.z;
        }

        bool operator<(const ChunkCoord& b) const {
            return x!=b.x ? x<b.x : y!=b.y ? y<b.y : z<b.z;
        }
    };
    struct BlockAddress {
        ChunkCoord chunk;
        Cell local;
    };

    struct ChunkTicket {
        ChunkCoord coord;
        std::uint64_t world, generation, revision;

        bool operator==(const ChunkTicket& b) const {
            return coord == b.coord && world == b.world && generation == b.generation && revision == b.revision;
        }
    };

    struct ChunkWindow {
        ChunkCoord first, last; // inclusive

        bool Contains(ChunkCoord c) const {
            return c.x >= first.x && c.x <= last.x && c.y >= first.y && c.y <= last.y &&
                   c.z >= first.z && c.z <= last.z;
        }
        bool operator==(const ChunkWindow& b) const { return first == b.first && last == b.last; }
    };

    inline int ChunkIndex(const int p) {
        constexpr int n = VoxelChunk::Size;
        // Floor division at negative multiples too, without negating INT_MIN.
        return p >= 0 ? p / n : -1 - ((-1 - p) / n);
    }

    inline Cell FirstCell(const ChunkCoord c) {
        constexpr int n = VoxelChunk::Size;
        return {c.x * n, c.y * n, c.z * n};
    }

    inline int CellIndex(Cell local) {
        constexpr int n = VoxelChunk::Size;
        return (local.x*n + local.y)*n + local.z;
    }

    inline Cell GlobalCell(ChunkCoord c, int index) {
        constexpr int n = VoxelChunk::Size;
        const auto base = FirstCell(c);
        return {base.x+index/(n*n), base.y+index/n%n, base.z+index%n};
    }

    inline BlockAddress Locate(const Cell global) {
        const ChunkCoord c{ChunkIndex(global.x), ChunkIndex(global.y),
                           ChunkIndex(global.z)};
        const Cell base = FirstCell(c);
        return {c, {global.x - base.x, global.y - base.y, global.z - base.z}};
    }
}
#endif //MGPU_VOXELS_CHUNKCOORD_H
