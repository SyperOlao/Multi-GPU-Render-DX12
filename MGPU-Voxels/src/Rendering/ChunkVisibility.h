#pragma once
#include "Scene/RenderScene.h"
#include "Voxels/ChunkCoord.h"
#include "Voxels/WorldSettings.h"
#include <climits>
#include <cmath>

namespace Common {
    inline Voxels::Cell CameraCell(Vector3 local, Voxels::Cell origin) {
        // Leave headroom for the outer ring, neighboring chunks and the exclusive end cell.
        const auto axis = [](float p, int offset) {
            constexpr int margin = Voxels::ViewSettings::MaxRadiusXZ + 3;
            constexpr double limit = INT_MAX - margin * Voxels::VoxelChunk::Size;
            const double cell = std::floor(p + 0.5) + offset;
            return static_cast<int>(std::clamp(cell, -limit, limit));
        };
        return {axis(local.x, origin.x), axis(local.y, origin.y), axis(local.z, origin.z)};
    }

    inline Voxels::ChunkCoord CameraChunk(Vector3 local, Voxels::Cell origin) {
        return Voxels::Locate(CameraCell(local,origin)).chunk;
    }

    inline Voxels::ChunkCoord StreamingCenter(Voxels::ChunkCoord camera, const Voxels::WorldConfig& config) {
        // At the world ceiling spend the unused upper layers below the eye
        // instead. With the default radius the sea stays visible from the sky.
        const int low=Voxels::ChunkIndex(config.world.minY);
        const int high=Voxels::ChunkIndex(config.world.maxY);
        const int radius=config.view.radiusY;
        camera.y=high-low<=2*radius ? low+(high-low)/2 : std::clamp(camera.y,low+radius,high-radius);
        return camera;
    }

    inline Vector3 RelativePosition(Voxels::Cell base, Voxels::Cell origin) {
        return {static_cast<float>(std::int64_t(base.x) - origin.x),
                static_cast<float>(std::int64_t(base.y) - origin.y),
                static_cast<float>(std::int64_t(base.z) - origin.z)};
    }

    inline DirectX::BoundingSphere WindowShadow(Voxels::Cell lo, Voxels::Cell hi, Voxels::Cell origin) {
        const auto half = RelativePosition(hi, lo) * 0.5f;
        return {RelativePosition(lo, origin) + half - Vector3{0.5f, 0.5f, 0.5f}, half.Length() + 1.f};
    }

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
