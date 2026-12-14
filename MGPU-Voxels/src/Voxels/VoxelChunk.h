//
// Created by SyperOlao on 14.12.2026.
//
#pragma once
#include <cstdint>
#ifndef MGPU_VOXELS_VOXELCHUNK_H
#define MGPU_VOXELS_VOXELCHUNK_H

namespace Voxels {
    class VoxelChunk {
    public:
        static constexpr int Size = 16;

        bool IsSolid(int x, int y, int z) const;
        void SetSolid(int x, int y, int z, bool solid);
    private:
        static bool Contains(int x, int y, int z);
        std::uint8_t cells[Size][Size][Size] {};
    };
}


#endif //MGPU_VOXELS_VOXELCHUNK_H
