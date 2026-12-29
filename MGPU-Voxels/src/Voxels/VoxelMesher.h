//
// Created by SyperOlao on 14.12.2026.
//

#ifndef MGPU_VOXELS_VOXELMESHER_H
#define MGPU_VOXELS_VOXELMESHER_H

#include "VoxelChunk.h"
#include "GeometryGenerator.h"
#include "ChunkNeighbors.h"

namespace Voxels {
    class VoxelMesher {
    public:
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
