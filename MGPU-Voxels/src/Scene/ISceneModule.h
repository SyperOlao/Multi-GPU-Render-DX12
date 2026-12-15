//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#ifndef MGPU_VOXELS_ISCENEMODULE_H
#define MGPU_VOXELS_ISCENEMODULE_H
namespace Common {
    class Scene;
    class VoxelAssets;

    class ISceneModule {
    public:
        virtual ~ISceneModule() = default;
        virtual void Attach(Scene& scene, VoxelAssets& assets) = 0;
        virtual void Update(Scene&, VoxelAssets&, float) {}
        virtual void Detach(Scene& scene, VoxelAssets& assets) = 0;
    };
}
#endif //MGPU_VOXELS_ISCENEMODULE_H