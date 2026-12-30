//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "Enums.h"
#include "RenderScene.h"
#include "GameObject.h"
#include "Camera.h"
#include <map>
#include <memory>
#ifndef MGPU_VOXELS_SCENE_H
#define MGPU_VOXELS_SCENE_H

namespace Common {
    [[nodiscard]] std::unique_ptr<GameObject> MakeSceneObject(ObjectKind kind);

    class Scene {
    public:
        EntityId AddObject(std::unique_ptr<GameObject> object);

        [[nodiscard]] GameObject *FindObject(EntityId id) const;

        void RemoveObject(EntityId id);

        void SetRenderable(EntityId id, RenderableDesc desc);
        void SetVisibility(EntityId id, float visibility) { objects_.at(id).renderable->visibility = visibility; }

        void SetActiveCamera(EntityId id);

        void SetShadowCaster(EntityId id);
        void SetShadowBounds(DirectX::BoundingSphere bounds) { shadowBounds_ = bounds; }

        [[nodiscard]] std::shared_ptr<Camera> ActiveCamera() const;

        void UpdateObjects() const;

        [[nodiscard]] RenderScene BuildRenderScene() const;

    private:
        struct Entry {
            std::unique_ptr<GameObject> object;
            std::optional<RenderableDesc> renderable;
        };
        // Monotonic IDs preserve draw order without shifting every later chunk on eviction.
        std::map<EntityId, Entry> objects_;
        EntityId nextId_ = 1;
        EntityId activeCamera_ = 0;
        EntityId shadowCaster_ = 0;
        DirectX::BoundingSphere shadowBounds_{{0, 0, 0}, 175.0f};
    };
}


#endif //MGPU_VOXELS_SCENE_H
