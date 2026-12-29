//
// Created by SyperOlao on 15.12.2026.
//

#ifndef MGPU_VOXELS_VOXELMODULE_H
#define MGPU_VOXELS_VOXELMODULE_H

#pragma once
#include "Enums.h"
#include "Profiling/FrameMetrics.h"
#include <utility>
#include "Scene/ISceneModule.h"
#include "Scene/RenderScene.h"
#include "Voxels/ChunkCoord.h"
#include "Voxels/VoxelChunk.h"
#include "Voxels/VoxelWorld.h"
#include "Voxels/MeshScheduler.h"
#include "Voxels/TerrainStream.h"

namespace Common {
    struct VoxelTimings {
        double generationMs = 0;
        double meshMs = 0;
        unsigned rebuilt = 0;
    };

    struct ChunkRenderData {
        EntityId entity = 0;
        MeshId mesh = 0;
    };

    class VoxelModule final : public ISceneModule {
    public:
        explicit VoxelModule(MeshingMode mode, int radius = 1);
        bool Idle() const { return world_.DirtyCount() == 0 && scheduler_.Idle(); }
        VoxelTimings TakeTimings() { return std::exchange(timings_, {}); }

        void BeginMetrics(Profiling::FrameMetrics* metrics);
        void SampleQueues();
        void Attach(Scene &, VoxelAssets &) override;
        void Update(Scene &, VoxelAssets &, float) override;
        void Detach(Scene &, VoxelAssets &) override;

        void SetBlock(int x, int y, int z, bool solid);
        void SelectBlock(Voxels::BlockType type) { selected_ = type; }
        void SetMeshingMode(MeshingMode mode);
        void ToggleMeshingMode();
        void ToggleGpuMeshing();
        const char* MesherName() const;
        void Fill(ChunkPattern pattern);
        void ToggleStreaming();
        void CollectMeshes(VoxelAssets& assets);
        void EditAt(const Scene &scene, const CameraView &view,
                    int x, int y, int width, int height, bool place);

    private:
        void SyncObjects(Scene& scene, VoxelAssets& assets);
        void UpdateWindow(Scene& scene);
        int radius_;
        bool streaming_ = false;
        bool syncNeeded_ = false;
        ChunkPattern pattern_ = ChunkPattern::Terrain;
        Voxels::TerrainStream terrain_;
        Voxels::MeshScheduler scheduler_;
        Voxels::VoxelWorld world_;
        VoxelTimings timings_;
        Profiling::FrameMetrics* metrics_ = nullptr;
        std::map<Voxels::ChunkCoord, ChunkRenderData> renderData_;
        MeshingMode mode_;
        bool gpuMeshing_ = false;
        Voxels::BlockType selected_ = Voxels::BlockType::Grass;
    };
}


#endif //MGPU_VOXELS_VOXELMODULE_H
