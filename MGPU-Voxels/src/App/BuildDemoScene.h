//
// Created by SyperOlao on 15.12.2026.
//

#ifndef MGPU_VOXELS_BUILDDEMOSCENE_H
#define MGPU_VOXELS_BUILDDEMOSCENE_H
#pragma once
namespace Voxels { struct WorldConfig; }
namespace Common {
    class SceneModules;
    class VoxelModule;
    VoxelModule& BuildDemoScene(SceneModules& modules, float aspectRatio, int radius,
                                const Voxels::WorldConfig& config);
}


#endif //MGPU_VOXELS_BUILDDEMOSCENE_H
