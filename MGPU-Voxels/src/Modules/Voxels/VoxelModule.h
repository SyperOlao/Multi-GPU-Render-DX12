//
// Created by SyperOlao on 15.12.2026.
//

#ifndef MGPU_VOXELS_VOXELMODULE_H
#define MGPU_VOXELS_VOXELMODULE_H

#pragma once
#include "Enums.h"
#include "Profiling/FrameMetrics.h"
#include <utility>
#include <set>
#include <string>
#include "Scene/ISceneModule.h"
#include "Scene/RenderScene.h"
#include "Voxels/ChunkCoord.h"
#include "Voxels/VoxelChunk.h"
#include "Voxels/VoxelWorld.h"
#include "Voxels/MeshScheduler.h"
#include "Voxels/TerrainStream.h"
#include "Voxels/WorldSave.h"
#include "Voxels/Weather.h"

namespace Common {
    struct VoxelTimings {
        double generationMs = 0;
        double meshMs = 0;
        unsigned rebuilt = 0;
    };

    struct ChunkRenderData {
        EntityId entity = 0;
        MeshId mesh = 0;
        float visibility = 1.f;
        int lod = 0;
        std::size_t waterFaces = 0;
        std::shared_ptr<const std::vector<Voxels::WaterFace>> water;
        std::uint64_t waterRevision = 0;
    };

    class VoxelModule final : public ISceneModule {
    public:
        VoxelModule(MeshingMode mode, int radius, const Voxels::WorldConfig& config);
        bool Idle() const {
            return !syncNeeded_ && !publishing_ && !world_.DirtyCount() && scheduler_.Idle() && terrain_.Idle();
        }
        VoxelTimings TakeTimings() { return std::exchange(timings_, {}); }

        void SetLimits(Voxels::StreamMemory limits);
        Voxels::StreamMemory Usage(const VoxelAssets& assets) const;
        void BeginMetrics(Profiling::FrameMetrics* metrics, Profiling::GenerationProbe* probe = nullptr);
        void SampleQueues(const VoxelAssets& assets);
        void Attach(Scene &, VoxelAssets &) override;
        void Update(Scene &, VoxelAssets &, float) override;
        void Detach(Scene &, VoxelAssets &) override;

        void SetBlock(int x, int y, int z, bool solid);
        void SelectBlock(Voxels::BlockType type) {
            if (static_cast<unsigned>(type) < Voxels::BlockCount && Voxels::Definition(type).placeable)
                selected_ = type;
        }
        Voxels::BlockType SelectedBlock() const { return selected_; }
        void SetMeshingMode(MeshingMode mode);
        void ToggleMeshingMode();
        void ToggleGpuMeshing();
        void ToggleGenerator(ID3D12CommandQueue* graphics, bool startup = false);
        const wchar_t* GeneratorName() const;
        const char* MesherName() const;
        std::wstring SurfaceStatus(const Scene& scene) const;
        bool HasBiomeMaps() const {
            return pattern_ == ChunkPattern::Terrain &&
                   terrain_.Config().world.generatorVersion >= Voxels::WorldSettings::BiomeVersion;
        }
        void Fill(ChunkPattern pattern);
        void OpenWorld(const Voxels::WorldConfig& config);
        void Restore(Scene& scene,const Voxels::WorldConfig& config,Voxels::WorldSave& save);
        Voxels::SavedCamera Viewpoint(const Scene& scene,const Voxels::WorldSave& save) const;
        const Voxels::TerrainStream& Terrain() const { return terrain_; }
        const Voxels::SnowState& Snow() const { return weather_.Snow(); }
        bool SupportsWeather() const { return pattern_==ChunkPattern::Terrain && !terrain_.Config().stage6; }
        void PrepareWeather(RenderScene& scene, double dt);
        void ResetEdits();
        bool Streaming() const { return streaming_; }
        void SetStreaming(bool enabled);
        void CollectMeshes(VoxelAssets& assets);
        void EditAt(const Scene &scene, const CameraView &view,
                    int x, int y, int width, int height, bool place, bool throughWater = false);

    private:
        static constexpr unsigned GpuBuildsPerFrame = 4;
        static constexpr unsigned EmptySlotsPerFrame = 16;
        void Edit(Voxels::Cell cell, Voxels::BlockType type);
        MeshId StageMesh(VoxelAssets& assets, Voxels::ChunkCoord c);
        void UpdateOrigin(Scene& scene);
        void SyncObjects(Scene& scene, VoxelAssets& assets, float dt);
        void PublishChunk(Scene& scene, VoxelAssets& assets, Voxels::ChunkCoord c, ChunkRenderData& item);
        void RetireChunks(Scene& scene, VoxelAssets& assets);
        void UpdateShadows(Scene& scene) const;
        void UpdateWindow(Scene& scene, VoxelAssets& assets);
        bool CanStage(VoxelAssets& assets, Voxels::StreamMemory cost);
        std::size_t MeshReserve() const;
        void UpdateBudget(VoxelAssets& assets);
        std::size_t waterFaces_=0;
        bool pressure_=false;
        unsigned reclaimTick_=0, cooling_=0;
        int radius_;
        int cameraOffsetY_ = 0;
        bool streaming_ = false;
        bool syncNeeded_ = false;
        bool publishing_ = false;
        Voxels::Cell origin_{}, shownLo_{}, shownHi_{};
        ChunkPattern pattern_ = ChunkPattern::Terrain;
        Voxels::TerrainStream terrain_;
        Voxels::Weather weather_;
        Voxels::MeshScheduler scheduler_;
        Voxels::VoxelWorld world_;
        VoxelTimings timings_;
        Profiling::FrameMetrics* metrics_ = nullptr;
        Profiling::GenerationProbe* generationProbe_ = nullptr;
        std::map<Voxels::ChunkCoord, ChunkRenderData> renderData_;
        struct StagedMesh { MeshId mesh = 0; Voxels::ChunkTicket ticket{}; };
        std::map<Voxels::ChunkCoord, StagedMesh> staged_;
        std::set<Voxels::ChunkCoord> fading_, dynamicWater_;
        std::vector<Voxels::Cell> changes_;
        bool weatherRefresh_ = true;
        bool resetScene_ = true;
        MeshingMode mode_;
        bool gpuMeshing_ = false;
        bool generatorInitialized_ = false, generatorUnavailable_ = false;
        Voxels::BlockType selected_ = Voxels::BlockType::Grass;
    };
}


#endif //MGPU_VOXELS_VOXELMODULE_H
