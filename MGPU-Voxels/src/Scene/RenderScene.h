//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "d3dUtil.h"
#include "ShaderBuffersData.h"
#include <DirectXCollision.h>
#include <cstdint>
#include <optional>
#include <vector>

#ifndef MGPU_VOXELS_RENDERSCENE_H
#define MGPU_VOXELS_RENDERSCENE_H

namespace Common {
    using EntityId = std::uint64_t;
    using MeshId = std::uint64_t;

    enum class MeshLayout {
        Triangles,
        VoxelQuads,
    };

    enum class RenderLayer {
        Opaque,
        AlphaCutout,
        Transparent,
        Sky
    };

    struct RenderableDesc {
        MeshId mesh = 0;
        std::optional<UINT> materialOverride;
        RenderLayer layer = RenderLayer::Opaque;
        bool castsShadow = true;
        bool writesNormals = true;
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

        void AddDirectionalLight(const LightData &light, bool castsShadow);
    };
}


#endif //MGPU_VOXELS_RENDERSCENE_H
