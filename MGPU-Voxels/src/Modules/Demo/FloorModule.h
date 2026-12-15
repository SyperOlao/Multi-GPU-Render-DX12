//
// Created by SyperOlao on 15.12.2026.
//

#ifndef MGPU_VOXELS_FLOORMODULE_H
#define MGPU_VOXELS_FLOORMODULE_H

#pragma once
#include "Scene/ISceneModule.h"
#include "Scene/RenderScene.h"

namespace Common {
    class FloorModule final : public ISceneModule {
    public:
        void Attach(Scene&, VoxelAssets&) override;
        void Detach(Scene&, VoxelAssets&) override;

    private:
        EntityId id_ = 0;
        MeshId mesh_ = 0;
    };
}

#endif //MGPU_VOXELS_FLOORMODULE_H