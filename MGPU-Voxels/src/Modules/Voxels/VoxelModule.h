//
// Created by SyperOlao on 15.12.2026.
//

#ifndef MGPU_VOXELS_VOXELMODULE_H
#define MGPU_VOXELS_VOXELMODULE_H

#pragma once
#include "Enums.h"
#include "Scene/ISceneModule.h"
#include "Scene/RenderScene.h"
#include "Voxels/VoxelChunk.h"
namespace Common {
    class VoxelModule final : public ISceneModule {
    public:
        explicit VoxelModule(MeshingMode mode);
        void Attach(Scene&, VoxelAssets&) override;
        void Update(Scene&, VoxelAssets&, float) override;
        void Detach(Scene&, VoxelAssets&) override;
        void SetBlock(int x, int y, int z, bool solid);
        void SetMeshingMode(MeshingMode mode);

        void ToggleMeshingMode();
        void Fill(ChunkPattern pattern);
        void EditAt(const Scene& scene, const CameraView& view,
                    int x, int y, int width, int height, bool place);
    private:
        void BuildMesh(VoxelAssets& assets);
        Voxels::VoxelChunk chunk_;
        MeshingMode mode_;
        bool dirty_ = false;
        EntityId entity_ = 0;
        MeshId mesh_ = 0;
    };
}


#endif //MGPU_VOXELS_VOXELMODULE_H
