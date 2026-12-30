//
// Created by SyperOlao on 15.12.2026.
//

#include "Scene.h"
#include "Light.h"
#include "Transform.h"
#include <stdexcept>

namespace Common {
    std::unique_ptr<GameObject> MakeSceneObject(ObjectKind kind) {
        switch (kind) {
            case ObjectKind::MainCamera:       return std::make_unique<GameObject>("MainCamera");
            case ObjectKind::DirectionalLight: return std::make_unique<GameObject>("Directional Light");
            case ObjectKind::Sky:              return std::make_unique<GameObject>("Sky");
            case ObjectKind::Floor:            return std::make_unique<GameObject>("Floor");
            case ObjectKind::Chunk:            return std::make_unique<GameObject>("Chunk");
        }
        throw std::invalid_argument("Unknown scene object kind");
    }

    EntityId Scene::AddObject(std::unique_ptr<GameObject> object) {
        if (!object)
            throw std::invalid_argument("Null scene object");
        const auto id = nextId_++;
        objects_.emplace_hint(objects_.end(), id, Entry{std::move(object), std::nullopt});
        return id;
    }

    GameObject *Scene::FindObject(const EntityId id) const {
        const auto it = objects_.find(id);
        return it == objects_.end() ? nullptr : it->second.object.get();
    }

    void Scene::RemoveObject(EntityId id) {
        if (!objects_.erase(id)) return;
        if (activeCamera_ == id) {
            activeCamera_ = 0;
        }
        if (shadowCaster_ == id) {
            shadowCaster_ = 0;
        }
    }

    void Scene::SetRenderable(EntityId id, RenderableDesc desc) {
        objects_.at(id).renderable = std::move(desc);
    }

    void Scene::SetActiveCamera(const EntityId id) {
        if (auto *object = FindObject(id); !object || !object->GetComponent<Camera>())
            throw std::invalid_argument("Expected a camera");
        activeCamera_ = id;
    }

    void Scene::SetShadowCaster(const EntityId id) {
        auto *object = FindObject(id);
        if (const auto light = object ? object->GetComponent<Light>() : nullptr; !light || light->Type() != Directional)
            throw std::invalid_argument("Expected a directional light");
        shadowCaster_ = id;
    }

    std::shared_ptr<Camera> Scene::ActiveCamera() const {
        auto *object = FindObject(activeCamera_);
        return object ? object->GetComponent<Camera>() : nullptr;
    }

    void Scene::UpdateObjects() const {
        for (const auto& [id, entry] : objects_)
            entry.object->Update();
    }

    RenderScene Scene::BuildRenderScene() const {
        RenderScene result;
        result.shadowBounds = shadowBounds_;
        if (auto camera = ActiveCamera()) {
            result.camera = CameraView{
                camera->GetViewMatrix(), camera->GetProjectionMatrix(),
                camera->gameObject->GetTransform()->GetWorldPosition(), camera->GetNearZ(),
                camera->GetFarZ()
            };
        }
        result.items.reserve(objects_.size());
        for (const auto& [id, entry] : objects_) {
            if (auto light = entry.object->GetComponent<Light>(); light && light->Type() == Directional) {
                result.AddDirectionalLight(light->GetData(), id == shadowCaster_);
            }
            if (!entry.renderable)
                continue;
            auto transform = entry.object->GetComponent<Transform>();
            result.items.push_back({transform->GetWorldMatrix(), transform->TextureTransform, *entry.renderable});
        }
        return result;
    }
}
