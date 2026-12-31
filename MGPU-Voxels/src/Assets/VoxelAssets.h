//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "Enums.h"
#include "Profiling/FrameMetrics.h"
#include "Scene/RenderScene.h"
#include "Rendering/GpuMesher.h"
#include "Voxels/VoxelMesher.h"
#include "Voxels/StreamBudget.h"
#include "AssetsLoader.h"
#include "BlockTiles.h"
#include "GModel.h"
#include "GDescriptor.h"
#include "GCommandQueue.h"
#include <deque>
#include <functional>
#include <unordered_map>
#ifndef MGPU_VOXELS_VOXELASSETS_H
#define MGPU_VOXELS_VOXELASSETS_H

namespace Common {
    struct FrameResource;

    class VoxelAssets {
    public:
        struct ModelVersion {
            std::shared_ptr<GModel> model;
            MeshLayout layout = MeshLayout::Triangles;
            std::shared_ptr<const Voxels::IndirectMesh> indirect;
            Profiling::TimePoint dirtySince{};
            std::shared_ptr<const Voxels::SurfaceRanges> ranges;
        };
        struct Upload {
            MeshId id;
            std::uint64_t revision;
            ModelVersion version;
            std::size_t bytes;
            std::optional<Voxels::GpuBuild> build;
        };
        using Batch = std::vector<Upload>;

        explicit VoxelAssets(const std::shared_ptr<GDevice>& device);
        void LoadStartupTextures();
        void RecordStartupModels(const std::shared_ptr<GCommandList>& cmd, bool stage6);
        void FinishStartup();
        UINT TextureCount() const;
        UINT MaterialCapacity();
        UINT MaterialIndex(BuiltinMaterial material) const;
        void CopyMaterialConstants(const FrameResource& frame);
        GDescriptor* Textures();
        UINT SkyIndex() const;
        UINT BlockTextureIndex() const { return TextureCount(); }
        const Voxels::TileIcons& BlockIcons() const { return blockIcons_; }

        MeshId FindMesh(BuiltinMesh mesh) const;
        ModelVersion ResolveMesh(MeshId id) const;
        void BeginMetrics(Profiling::FrameMetrics* metrics) { metrics_ = metrics; }
        void ObserveMainDraw(MeshId id);
        MeshId CreateMeshSlot();
        void RemoveMesh(MeshId id);
        bool MeshReady(MeshId id) const { return slots_.at(id).ready; }
        void QueueMesh(MeshId id, GeometryGenerator::MeshData data, MeshLayout layout,
                       std::function<bool()> current = {}, Profiling::TimePoint dirtySince = {});
        void QueueGpuMesh(MeshId id, const Voxels::ChunkNeighbors& chunk, bool merge,
                          std::function<bool()> current, Profiling::TimePoint dirtySince = {},
                          std::shared_ptr<const Voxels::GpuBlocks> generated = {}, Voxels::ChunkLod lod = {});
        Batch RecordUploads(const std::shared_ptr<GCommandList>& cmd);
        void MarkSubmitted(Batch batch, UINT64 fence);
        bool Idle() const { return pending_.empty() && inFlight_.empty(); }
        bool UploadsFull() const;
        static Voxels::StreamMemory MeshCost(const GeometryGenerator::MeshData& data);
        Voxels::StreamMemory MeshUsage() const;
        void ReclaimMeshes(std::size_t reserve);
        void PublishCompletedUploads(const GCommandQueue& queue);

    private:
        void LoadStudyTexture(const std::shared_ptr<GCommandList>& cmdList);
        void GenerateMipMaps();
        void BuildBlockTextures(const std::shared_ptr<GCommandList>& cmd, bool stage6);
        void BuildMaterials();
        struct Slot {
            ModelVersion current;
            bool ready = true; // An empty slot needs no upload.
            std::uint64_t revision = 0;
            std::function<bool()> stillCurrent;
        };
        struct Request {
            GeometryGenerator::MeshData data;
            MeshLayout layout;
            std::unique_ptr<Voxels::GpuMeshInput> gpu;
            bool merge = false;
            Profiling::TimePoint dirtySince{};
        };
        void Queue(MeshId id, Request request, std::function<bool()> current);
        struct InFlight {
            Batch batch;
            UINT64 fence;
            Profiling::TimePoint submitted{};
        };

        std::shared_ptr<GDevice> device_;
        Voxels::GpuMesher gpuMesher_;
        AssetsLoader loader;
        GDescriptor srvHeap;
        std::shared_ptr<GTexture> blockTextures_;
        Voxels::TileIcons blockIcons_{};
        std::unordered_map<BuiltinTexture, UINT> textureIndices_;
        std::unordered_map<BuiltinMaterial, UINT> materialIndices_;
        MeshId nextId_ = 1;
        std::unordered_map<MeshId, Slot> slots_;
        std::unordered_map<BuiltinMesh, MeshId> builtinMeshes_;
        std::unordered_map<MeshId, Request> pending_;
        std::deque<InFlight> inFlight_;
        // Models can outlive their slot in a submitted frame or the retirement queue.
        struct Allocation { std::weak_ptr<GModel> model; Voxels::StreamMemory cost; };
        std::vector<Allocation> models_;
        Voxels::StreamMemory modelBytes_{};
        Profiling::FrameMetrics* metrics_ = nullptr;
    };
}

#endif //MGPU_VOXELS_VOXELASSETS_H
