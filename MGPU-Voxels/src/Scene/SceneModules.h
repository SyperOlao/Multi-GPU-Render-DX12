//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "ISceneModule.h"
#include <memory>
#include <vector>
#ifndef MGPU_VOXELS_SCENEMODULES_H
#define MGPU_VOXELS_SCENEMODULES_H

namespace Common {
    class SceneModules {
    public:
        void Add(std::unique_ptr<ISceneModule> module);

        void AttachAll(Scene &scene, VoxelAssets &assets);

        void UpdateAll(Scene &scene, VoxelAssets &assets, float deltaSeconds) const;

        void DetachAll(Scene &scene, VoxelAssets &assets);

    private:
        std::vector<std::unique_ptr<ISceneModule> > modules_;
        std::size_t attached_ = 0;
    };
}


#endif //MGPU_VOXELS_SCENEMODULES_H
