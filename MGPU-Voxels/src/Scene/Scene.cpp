//
// Created by SyperOlao on 15.12.2026.
//

#include "Scene.h"
#include "Light.h"
#include "Transform.h"
#include <algorithm>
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
        objects_.push_back({id, std::move(object), std::nullopt});
        return id;
    }

    GameObject *Scene::FindObject(const EntityId id) const {
        for (const auto &entry: objects_) {
            if (entry.id == id) {
                return entry.object.get();
            }
        }
        return nullptr;
    }

    void Scene::RemoveObject(EntityId id) {
        const auto it = std::find_if(objects_.begin(), objects_.end(),
                                     [id](const Entry &entry) { return entry.id == id; });
        if (it == objects_.end()) {
            return;
        }
        if (activeCamera_ == id) {
            activeCamera_ = 0;
        }
        if (shadowCaster_ == id) {
            shadowCaster_ = 0;
        }
        objects_.erase(it);
    }

    void Scene::SetRenderable(EntityId id, RenderableDesc desc) {
        for (auto &entry: objects_) {
            if (entry.id == id) {
                entry.renderable = desc;
                return;
            }
        }
        throw std::out_of_range("Unknown scene object");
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
        for (auto &entry: objects_)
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
        for (auto &entry: objects_) {
            if (auto light = entry.object->GetComponent<Light>(); light && light->Type() == Directional) {
                result.AddDirectionalLight(light->GetData(), entry.id == shadowCaster_);
            }
            if (!entry.renderable)
                continue;
            auto transform = entry.object->GetComponent<Transform>();
            result.items.push_back({transform->GetWorldMatrix(), transform->TextureTransform, *entry.renderable});
        }
        return result;
    }
}
