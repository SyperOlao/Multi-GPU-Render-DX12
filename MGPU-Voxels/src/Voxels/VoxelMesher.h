//
// Created by SyperOlao on 14.12.2026.
//

#ifndef MGPU_VOXELS_VOXELMESHER_H
#define MGPU_VOXELS_VOXELMESHER_H

#include "VoxelChunk.h"
#include "GeometryGenerator.h"
#include "ChunkNeighbors.h"

namespace Voxels {
    class VoxelWorld;
    struct ChunkCoord;
    // Same compact ranges as VoxelMeshing.hlsl. The water rectangles are
    // combined across all visible chunks and sorted again for each camera.
    struct SurfaceRanges {
        unsigned opaque = 0, leaves = 0;
        std::vector<unsigned> water;

        static SurfaceRanges Partition(GeometryGenerator::MeshData& mesh);
    };

    class VoxelMesher {
    public:
        static std::vector<unsigned> BuildWater(const ChunkNeighbors& chunk);
        static std::vector<unsigned> BuildWater(const VoxelWorld& world, ChunkCoord c);
        static GeometryGenerator::MeshData BuildCulling(const ChunkNeighbors& chunk);
        static GeometryGenerator::MeshData BuildGreedyMeshing(const ChunkNeighbors& chunk);
        static GeometryGenerator::MeshData BuildBinaryGreedy(const ChunkNeighbors& chunk,
                                                             bool fastUniform = true);


        static GeometryGenerator::MeshData BuildCulling(
            const VoxelChunk &chunk);

        static GeometryGenerator::MeshData BuildGreedyMeshing(
           const VoxelChunk &chunk);
    };
}
#endif //MGPU_VOXELS_VOXELMESHER_H
