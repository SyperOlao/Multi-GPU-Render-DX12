#pragma once
#include "Scene/RenderScene.h"
#include "Voxels/VoxelChunk.h"

namespace Common {
    inline DirectX::BoundingFrustum CameraFrustum(const CameraView& camera) {
        DirectX::BoundingFrustum local, world;
        DirectX::BoundingFrustum::CreateFromMatrix(local, camera.projection);
        local.Transform(world, camera.view.Invert());
        return world;
    }

    inline bool ChunkVisible(const DirectX::BoundingFrustum& frustum, const Matrix& world) {
        constexpr float radius = Voxels::VoxelChunk::Size * 0.5f;
        constexpr float center = radius - 0.5f; // Cell centers lie at integer positions.
        const DirectX::BoundingBox local({center, center, center}, {radius, radius, radius});
        DirectX::BoundingBox bounds;
        local.Transform(bounds, world);
        return frustum.Intersects(bounds);
    }
}
