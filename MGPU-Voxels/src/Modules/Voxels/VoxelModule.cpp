//
// Created by SyperOlao on 15.12.2026.
//

#include "VoxelModule.h"
#include "Scene/Scene.h"
#include "Assets/VoxelAssets.h"
#include "Voxels/VoxelMesher.h"
#include "Transform.h"
#include <random>
#include <stdexcept>
#include "Voxels/VoxelTerrain.h"

#include "Voxels/VoxelRaycast.h"

namespace Common {
    VoxelModule::VoxelModule(const MeshingMode mode) : mode_(mode) {
    }

    void VoxelModule::Attach(Scene &scene, VoxelAssets &assets) {
        Fill(ChunkPattern::Terrain);
        world_.MarkAllDirty();

        for (const auto &pair: world_.Chunks()) {
            const auto c = pair.first;
            const auto base = Voxels::FirstCell(c);
            auto object = MakeSceneObject(ObjectKind::Chunk);
            object->GetTransform()->SetPosition({
                static_cast<float>(base.x),
                static_cast<float>(base.y),
                static_cast<float>(base.z)
            });

            auto& item = renderData_.try_emplace(c).first->second;
            item.mesh = assets.CreateMeshSlot();
            item.entity = scene.AddObject(std::move(object));
            scene.SetRenderable(item.entity, {
                                    item.mesh, assets.MaterialIndex(BuiltinMaterial::Seamless)
                                });
        }
        RebuildDirty(assets);
    }

    void VoxelModule::SetBlock(const int x, const int y, const int z, const bool solid) {
        world_.SetBlock({x, y, z}, solid);
    }

    void VoxelModule::SetMeshingMode(const MeshingMode mode) {
        if (mode_ == mode)
            return;
        mode_ = mode;
        world_.MarkAllDirty();
    }


    void VoxelModule::Update(Scene &, VoxelAssets &assets, float) {
        RebuildDirty(assets);
    }

    void VoxelModule::Detach(Scene &scene, VoxelAssets &assets) {
        for (const auto &pair: renderData_) {
            const auto &item = pair.second;
            if (item.entity) scene.RemoveObject(item.entity);
            if (item.mesh) assets.RemoveMesh(item.mesh);
        }
        renderData_.clear();
    }

    void VoxelModule::ToggleMeshingMode() {
        SetMeshingMode(mode_ == MeshingMode::Greedy
                           ? MeshingMode::Culling
                           : MeshingMode::Greedy);
    }

    void VoxelModule::Fill(const ChunkPattern pattern) {
        if (pattern == ChunkPattern::Terrain) {
            Voxels::VoxelTerrain::Fill(world_);
            return;
        }
        std::mt19937 rng{42u};
        const auto lo = world_.MinCell();
        const auto hi = world_.EndCell();
        for (int x = lo.x; x < hi.x; ++x)
            for (int y = lo.y; y < hi.y; ++y)
                for (int z = lo.z; z < hi.z; ++z) {
                    bool solid = true;
                    if (pattern == ChunkPattern::Random)
                        solid = (rng() & 1u) != 0;
                    else if (pattern == ChunkPattern::Checkerboard)
                        solid = (x + y + z) % 2 == 0;
                    SetBlock(x, y, z, solid);
                }
    }

    void VoxelModule::RebuildDirty(VoxelAssets &assets) {
        while (const auto next = world_.NextDirty()) {
            const auto c = *next;
            const auto& item = renderData_.at(c);
            const auto neighbors = world_.Neighbors(c);
            auto data = mode_ == MeshingMode::Greedy
                      ? Voxels::VoxelMesher::BuildGreedyMeshing(neighbors)
                      : Voxels::VoxelMesher::BuildCulling(neighbors);

            const auto quads = data.Indices32.size() / 6;
            const std::string mode = mode_ == MeshingMode::Greedy ? "Greedy" : "Culling";
            const auto line = "[Voxels] " + mode + " (" + std::to_string(c.x) + ","
                            + std::to_string(c.y) + "," + std::to_string(c.z)
                            + ") quads=" + std::to_string(quads) + "\n";
            OutputDebugStringA(line.c_str());

            assets.QueueMesh(item.mesh, std::move(data), MeshLayout::VoxelQuads);
            world_.MarkMeshQueued(c);
        }
    }

    void VoxelModule::EditAt(const Scene &scene, const CameraView &view, const int x, const int y, const int width,
                             const int height,
                             const bool place) {
        if (x < 0 || y < 0 || x >= width || y >= height)
            return;
        const auto unproject = [&](const float depth) {
            const auto pixel = DirectX::XMVectorSet(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, depth, 1.0f);
            return Vector3(DirectX::XMVector3Unproject(
                pixel, 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height),
                0.0f, 1.0f, view.projection, view.view, DirectX::XMMatrixIdentity()));
        };
        const auto origin = unproject(0.0f);
        const auto direction = unproject(0.5f) - origin;
        const auto hit = Voxels::Raycast(world_, origin, direction);
        if (!hit || (place && !hit->placement))
            return;

        const auto target = place ? *hit->placement : hit->block;
        SetBlock(target.x, target.y, target.z, place);
    }
}
