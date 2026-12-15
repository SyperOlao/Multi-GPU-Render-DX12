//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "Scene/ISceneModule.h"
#include "Scene/RenderScene.h"
#ifndef MGPU_VOXELS_CAMERAMODULE_H
#define MGPU_VOXELS_CAMERAMODULE_H

namespace Common {
    class CameraModule final : public ISceneModule {
    public:
        explicit CameraModule(float aspectRatio);

        void Attach(Scene &, VoxelAssets &) override;

        void Detach(Scene &, VoxelAssets &) override;

    private:
        float aspectRatio_;
        EntityId id_ = 0;
    };
}


#endif //MGPU_VOXELS_CAMERAMODULE_H
