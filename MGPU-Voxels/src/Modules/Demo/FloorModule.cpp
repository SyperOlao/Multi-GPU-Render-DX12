//
// Created by SyperOlao on 15.12.2026.
//

#include "FloorModule.h"
#include "Scene/Scene.h"
#include "Assets/VoxelAssets.h"
#include "Transform.h"

namespace Common {
    void FloorModule::Attach(Scene &scene, VoxelAssets &assets) {
        mesh_ = assets.CreateMeshSlot();
        GeometryGenerator generator;
        assets.QueueMesh(mesh_, generator.CreateGrid(16.0f, 16.0f, 2, 2), MeshLayout::Triangles);
        auto object = MakeSceneObject(ObjectKind::Floor);
        object->GetTransform()->SetPosition({7.5f, -0.5f, 7.5f});
        id_ = scene.AddObject(std::move(object));
        scene.SetRenderable(id_, {mesh_, assets.MaterialIndex(BuiltinMaterial::Seamless)});
    }

    void FloorModule::Detach(Scene &scene, VoxelAssets &assets) {
        scene.RemoveObject(id_);
        id_ = 0;
        assets.RemoveMesh(mesh_);
        mesh_ = 0;
    }
}
