//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "Enums.h"
#include "d3dUtil.h"
#include "ShaderBuffersData.h"
#include <DirectXCollision.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#ifndef MGPU_VOXELS_RENDERSCENE_H
#define MGPU_VOXELS_RENDERSCENE_H

namespace Voxels { struct SurfaceTile; struct WeatherSprite; struct WaterFace; struct SnowCap; }

namespace Common {
    using EntityId = std::uint64_t;
    using MeshId = std::uint64_t;

    struct RenderableDesc {
        MeshId mesh = 0;
        std::optional<UINT> materialOverride;
        RenderLayer layer = RenderLayer::Opaque;
        bool castsShadow = true;
        bool writesNormals = true;
        std::shared_ptr<const Voxels::SurfaceTile> surface;
        std::shared_ptr<const std::vector<Voxels::WaterFace>> shapedWater;
        float visibility = 1.f;
    };

    struct RenderItem {
        Matrix world;
        Matrix textureTransform;
        RenderableDesc renderable;
    };

    struct CameraView {
        Matrix view;
        Matrix projection;
        Vector3 position;
        float nearZ;
        float farZ;
    };


    struct RenderScene {
        std::optional<CameraView> camera;
        std::vector<LightData> directionalLights;
        bool hasShadowLight = false;
        DirectX::BoundingSphere shadowBounds{};
        std::vector<RenderItem> items;
        float terrainRadius = 0.f;
        float overcast = 0.f;
        // Consumed by PrepareFrame before the next simulation step.
        const std::vector<Voxels::WeatherSprite>* weather = nullptr;
        const std::vector<Voxels::SnowCap>* snowCover = nullptr;

        void AddDirectionalLight(const LightData &light, bool castsShadow);
    };
}


#endif //MGPU_VOXELS_RENDERSCENE_H
