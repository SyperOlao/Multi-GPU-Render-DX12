//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "Scene/ISceneModule.h"
#include "Scene/RenderScene.h"
#include <array>

#ifndef MGPU_VOXELS_LIGHTINGMODULE_H
#define MGPU_VOXELS_LIGHTINGMODULE_H

namespace Common {
    class LightingModule final : public ISceneModule {
    public:
        void Attach(Scene&, VoxelAssets&) override;
        void Update(Scene&, VoxelAssets&, float deltaSeconds) override;
        void Detach(Scene&, VoxelAssets&) override;

    private:
        std::array<EntityId, 3> ids_{};
        float angle_ = 0;
    };
}

#endif //MGPU_VOXELS_LIGHTINGMODULE_H