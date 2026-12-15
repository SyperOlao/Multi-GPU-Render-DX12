//
// Created by SyperOlao on 15.12.2026.
//

#include "SceneModules.h"
#include <stdexcept>

namespace Common {
    void SceneModules::Add(std::unique_ptr<ISceneModule> module) {
        if (attached_ || !module)
            throw std::logic_error("Invalid module registration");
        modules_.push_back(std::move(module));
    }

    void SceneModules::AttachAll(Scene &scene, VoxelAssets &assets) {
        if (attached_)
            throw std::logic_error("Modules already attached");
        try {
            while (attached_ < modules_.size()) {
                const auto &module = modules_[attached_++];
                module->Attach(scene, assets);
            }
        } catch (...) {
            DetachAll(scene, assets);
            throw;
        }
    }

    void SceneModules::UpdateAll(Scene &scene, VoxelAssets &assets, float deltaSeconds) const {
        for (std::size_t i = 0; i < attached_; ++i)
            modules_[i]->Update(scene, assets, deltaSeconds);
    }

    void SceneModules::DetachAll(Scene &scene, VoxelAssets &assets) {
        while (attached_ > 0)
            modules_[--attached_]->Detach(scene, assets);
    }
}
