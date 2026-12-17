//
// Created by SyperOlao on 15.12.2026.
//
#include "CameraModule.h"
#include "Scene/Scene.h"
#include "Controllers/Camera/VoxelCameraController.h"
#include "Transform.h"

namespace Common {
    CameraModule::CameraModule(const float aspectRatio) : aspectRatio_(aspectRatio) {
    }

    void CameraModule::Attach(Scene &scene, VoxelAssets &) {
        auto object = MakeSceneObject(ObjectKind::MainCamera);
        object->GetTransform()->SetPosition({-0.5f, 33.0f, 42.0f});
        object->GetTransform()->SetEulerRotate({-31.0f, 0.0f, 0.0f});
        object->AddComponent(std::make_shared<VoxelCameraController>());
        object->AddComponent(std::make_shared<Camera>(aspectRatio_));
        id_ = scene.AddObject(std::move(object));
        scene.SetActiveCamera(id_);
    }

    void CameraModule::Detach(Scene &scene, VoxelAssets &) {
        scene.RemoveObject(id_);
        id_ = 0;
    }
}
