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

#include "Voxels/VoxelRaycast.h"

namespace Common {
    VoxelModule::VoxelModule(MeshingMode mode) : mode_(mode) {
    }

    void VoxelModule::Attach(Scene &scene, VoxelAssets &assets) {
        Fill(ChunkPattern::Full);
        SetBlock(Voxels::VoxelChunk::Size - 1, Voxels::VoxelChunk::Size - 1, 5, false);

        mesh_ = assets.CreateMeshSlot();
        auto object = MakeSceneObject(ObjectKind::Chunk);
        object->GetTransform()->SetEulerRotate({-0.5f, 0, 0});
        entity_ = scene.AddObject(std::move(object));
        scene.SetRenderable(entity_, {mesh_, assets.MaterialIndex(BuiltinMaterial::Seamless)});
        BuildMesh(assets);
    }

    void VoxelModule::SetBlock(const int x, const int y, const int z, const bool solid) {
        constexpr int size = Voxels::VoxelChunk::Size;
        if (x < 0 || y < 0 || z < 0 || x >= size || y >= size || z >= size)
            throw std::out_of_range("Voxel coordinates");
        if (chunk_.IsSolid(x, y, z) == solid)
            return;
        chunk_.SetSolid(x, y, z, solid);
        dirty_ = true;
    }

    void VoxelModule::SetMeshingMode(const MeshingMode mode) {
        if (mode_ == mode)
            return;
        mode_ = mode;
        dirty_ = true;
    }

    void VoxelModule::BuildMesh(VoxelAssets &assets) {
        auto data = mode_ == MeshingMode::Greedy
                        ? Voxels::VoxelMesher::BuildGreedyMeshing(chunk_)
                        : Voxels::VoxelMesher::BuildCulling(chunk_);
        const std::string mode = mode_ == MeshingMode::Greedy ? "Greedy" : "Culling";
        const auto message = "[Voxels] " + mode + "  quads=" +
                             std::to_string(data.Indices32.size() / 6) + "\n";
        OutputDebugStringA(message.c_str());

        assets.QueueMesh(mesh_, std::move(data), MeshLayout::VoxelQuads);
        dirty_ = false;
    }

    void VoxelModule::Update(Scene &, VoxelAssets &assets, float) {
        if (dirty_)
            BuildMesh(assets);
    }

    void VoxelModule::Detach(Scene &scene, VoxelAssets &assets) {
        scene.RemoveObject(entity_);
        assets.RemoveMesh(mesh_);
        entity_ = 0;
        mesh_ = 0;
    }

    void VoxelModule::ToggleMeshingMode() {
        SetMeshingMode(mode_ == MeshingMode::Greedy
                           ? MeshingMode::Culling
                           : MeshingMode::Greedy);
    }

    void VoxelModule::Fill(ChunkPattern pattern) {
        constexpr int size = Voxels::VoxelChunk::Size;
        std::mt19937 rng{42u};
        for (int x = 0; x < size; ++x) {
            for (int y = 0; y < size; ++y) {
                for (int z = 0; z < size; ++z) {
                    bool solid = true;
                    if (pattern == ChunkPattern::Random) {
                        solid = (rng() & 1u) != 0;
                    } else if (pattern == ChunkPattern::Checkerboard) {
                        solid = (x + y + x + z) % 2 == 0;
                    }
                    SetBlock(x, y, z, solid);
                }
            }
        }
    }

    void VoxelModule::EditAt(const Scene &scene, const CameraView &view, int x, int y, int width, int height,
                             bool place) {
        if (x < 0 || y < 0 || x >= width || y >= height) {
            return;
        }
        const auto object = scene.FindObject(entity_);
        if (!object) { return; }
        const auto world = object->GetTransform()->GetWorldMatrix();
        const auto unproject = [&](float depth) {
            const auto pixel = DirectX::XMVectorSet(x + 0.5f, y + 0.5f, depth, 1.0f);
            return DirectX::SimpleMath::Vector3(DirectX::XMVector3Unproject(
            pixel, 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height),
                           0.0f, 1.0f, view.projection, view.view, world));
        };
        const auto origin = unproject(0.0f);
        const auto direction = unproject(0.5f) - origin;
        const auto hit =  Voxels::Raycast(chunk_, origin, direction);
        if (!hit || (place && !hit->placement))
            return;
        const auto target = place ? *hit->placement : hit->block;
        SetBlock(target.x, target.y, target.z, place);
    }
}
