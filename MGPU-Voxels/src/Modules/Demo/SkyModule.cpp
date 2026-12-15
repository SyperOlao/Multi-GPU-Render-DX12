//
// Created by SyperOlao on 15.12.2026.
//

#include "SkyModule.h"
#include "Scene/Scene.h"
#include "Assets/VoxelAssets.h"
#include "Transform.h"

namespace Common {
    void SkyModule::Attach(Scene& scene, VoxelAssets& assets) {
        auto object = MakeSceneObject(ObjectKind::Sky);
        object->GetTransform()->SetScale({500, 500, 500});
        id_ = scene.AddObject(std::move(object));
        scene.SetRenderable(id_, {assets.FindMesh(BuiltinMesh::Sphere), assets.MaterialIndex(BuiltinMaterial::Sky),
                                  RenderLayer::Sky, false, false});
    }

    void SkyModule::Detach(Scene& scene, VoxelAssets&) {
        scene.RemoveObject(id_);
        id_ = 0;
    }
}
