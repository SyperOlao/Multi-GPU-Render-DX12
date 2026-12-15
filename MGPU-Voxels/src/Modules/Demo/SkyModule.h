//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "Scene/ISceneModule.h"
#include "Scene/RenderScene.h"
#ifndef MGPU_VOXELS_SKYMODULE_H
#define MGPU_VOXELS_SKYMODULE_H

namespace Common {
    class SkyModule final : public ISceneModule {
    public:
        void Attach(Scene &, VoxelAssets &) override;

        void Detach(Scene &, VoxelAssets &) override;

    private:
        EntityId id_ = 0;
    };
}

#endif //MGPU_VOXELS_SKYMODULE_H
