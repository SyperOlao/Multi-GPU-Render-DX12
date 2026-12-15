//
// Created by SyperOlao on 15.12.2026.
//

#include "VoxelModule.h"
#include "Scene/Scene.h"
#include "Assets/VoxelAssets.h"
#include "Voxels/VoxelMesher.h"
#include "Transform.h"
#include <stdexcept>

namespace Common {
    VoxelModule::VoxelModule(MeshingMode mode) : mode_(mode) {
    }

    void VoxelModule::Attach(Scene &scene, VoxelAssets &assets) {
        constexpr int size = Voxels::VoxelChunk::Size;
        for (int x = 0; x < size; ++x) {
            for (int y = 0; y < size; ++y) {
                for (int z = 0; z < size; ++z) {
                    chunk_.SetSolid(x, y, z, true);
                }
            }
        }
        chunk_.SetSolid(size - 1, size - 1, 5, false);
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
        assets.QueueMesh(mesh_, std::move(data), MeshLayout::VoxelQuads);
        dirty_ = false;
    }

    void VoxelModule::Update(Scene&, VoxelAssets& assets, float) {
        if (dirty_)
            BuildMesh(assets);
    }

    void VoxelModule::Detach(Scene& scene, VoxelAssets& assets) {
        scene.RemoveObject(entity_);
        assets.RemoveMesh(mesh_);
        entity_ = 0;
        mesh_ = 0;
    }
}
