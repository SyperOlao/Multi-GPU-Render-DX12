//
// Created by SyperOlao on 15.12.2026.
//

#include "BuildDemoScene.h"
#include "Scene/SceneModules.h"
#include "Modules/Demo/CameraModule.h"
#include "Modules/Demo/LightingModule.h"
#include "Modules/Demo/SkyModule.h"
#include "Modules/Demo/FloorModule.h"
#include "Modules/Voxels/VoxelModule.h"

namespace Common {
    VoxelModule &BuildDemoScene(SceneModules &modules, float aspectRatio, int radius,
                                const Voxels::WorldConfig& config) {
        modules.Add(std::make_unique<CameraModule>(aspectRatio));
        modules.Add(std::make_unique<LightingModule>());
        modules.Add(std::make_unique<SkyModule>());

        auto voxels = std::make_unique<VoxelModule>(MeshingMode::Greedy, radius, config);
        VoxelModule &result = *voxels;
        modules.Add(std::move(voxels));
        return result;
    }
}
