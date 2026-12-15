//
// Created by SyperOlao on 15.12.2026.
//

#include "LightingModule.h"
#include "Scene/Scene.h"
#include "Light.h"

namespace Common {
    namespace {
        constexpr Vector3 directions[] = {
            {0.57735f, -0.57735f, 0.57735f}, {-0.57735f, -0.57735f, 0.57735f}, {0, -0.707f, -0.707f}
        };
        constexpr Vector3 strengths[] = {{0.9f, 0.8f, 0.7f}, {0.4f, 0.4f, 0.4f}, {0.2f, 0.2f, 0.2f}};
    }

    void LightingModule::Attach(Scene &scene, VoxelAssets &) {
        angle_ = 0;
        for (std::size_t i = 0; i < ids_.size(); ++i) {
            auto object = MakeSceneObject(ObjectKind::DirectionalLight);
            const auto light = std::make_shared<Light>(Directional);
            light->Direction(directions[i]);
            light->Strength(strengths[i]);
            object->AddComponent(light);
            ids_[i] = scene.AddObject(std::move(object));
        }
        scene.SetShadowCaster(ids_.front());
    }

    void LightingModule::Update(Scene &scene, VoxelAssets &, float deltaSeconds) {
        angle_ += 0.1f * deltaSeconds;
        auto rotation = Matrix::CreateRotationY(angle_);
        for (std::size_t i = 0; i < ids_.size(); ++i) {
            if (auto *object = scene.FindObject(ids_[i]))
                object->GetComponent<Light>()->Direction(Vector3::TransformNormal(directions[i], rotation));
        }
    }

    void LightingModule::Detach(Scene &scene, VoxelAssets &) {
        for (const auto id: ids_)
            scene.RemoveObject(id);
        ids_.fill(0);
    }
}
