//
// Created by SyperOlao on 15.12.2026.
//

#ifndef MGPU_VOXELS_VOXELMODULE_H
#define MGPU_VOXELS_VOXELMODULE_H

#pragma once
#include "Enums.h"
#include "Scene/ISceneModule.h"
#include "Scene/RenderScene.h"
#include "Voxels/ChunkCoord.h"
#include "Voxels/VoxelChunk.h"
#include "Voxels/VoxelWorld.h"

namespace Common {
    struct ChunkRenderData {
        Voxels::ChunkCoord coord{};
        EntityId entity = 0;
        MeshId mesh = 0;
    };

    class VoxelModule final : public ISceneModule {
    public:
        explicit VoxelModule(MeshingMode mode);

        void Attach(Scene &, VoxelAssets &) override;
        void Update(Scene &, VoxelAssets &, float) override;
        void Detach(Scene &, VoxelAssets &) override;

        void SetBlock(int x, int y, int z, bool solid);
        void SetMeshingMode(MeshingMode mode);
        void ToggleMeshingMode();
        void Fill(ChunkPattern pattern);
        void EditAt(const Scene &scene, const CameraView &view,
                    int x, int y, int width, int height, bool place);

    private:
        void RebuildDirty(VoxelAssets& assets);
        Voxels::VoxelWorld world_{{0, 0, 0}, {1, 0, 0}};
        std::vector<ChunkRenderData> renderData_;
        MeshingMode mode_;
    };
}


#endif //MGPU_VOXELS_VOXELMODULE_H
