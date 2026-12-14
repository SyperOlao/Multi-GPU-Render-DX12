//
// Created by SyperOlao on 14.12.2026.
//

#ifndef MGPU_VOXELS_VOXELMESHER_H
#define MGPU_VOXELS_VOXELMESHER_H

#include "VoxelChunk.h"
#include "GeometryGenerator.h"
#include "../../../Common/GeometryGenerator.h"

namespace Voxels {
    class VoxelMesher {
    public:
        static GeometryGenerator::MeshData Build(
            const VoxelChunk &chunk);
    };
}
#endif //MGPU_VOXELS_VOXELMESHER_H