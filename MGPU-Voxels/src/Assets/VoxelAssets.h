//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "Scene/RenderScene.h"
#include "AssetsLoader.h"
#include "GModel.h"
#include "GDescriptor.h"
#include "GCommandQueue.h"
#include <deque>
#include <unordered_map>
#ifndef MGPU_VOXELS_VOXELASSETS_H
#define MGPU_VOXELS_VOXELASSETS_H

namespace Common {
    struct FrameResource;

    enum class BuiltinMaterial { Seamless, Sky };
    enum class BuiltinMesh { Sphere, Quad };

    class VoxelAssets {
    public:
        struct ModelVersion {
            std::shared_ptr<GModel> model;
            MeshLayout layout = MeshLayout::Triangles;
        };
        struct Upload {
            MeshId id;
            std::uint64_t revision;
            ModelVersion version;
        };
        using Batch = std::vector<Upload>;

        explicit VoxelAssets(const std::shared_ptr<GDevice>& device);
        void LoadStartupTextures();
        void RecordStartupModels(const std::shared_ptr<GCommandList>& cmd);
        void FinishStartup();
        UINT TextureCount() const;
        UINT MaterialCapacity();
        UINT MaterialIndex(BuiltinMaterial material) const;
        void CopyMaterialConstants(const FrameResource& frame);
        GDescriptor* Textures();
        UINT SkyIndex() const;

        MeshId FindMesh(BuiltinMesh mesh) const;
        ModelVersion ResolveMesh(MeshId id) const;
        MeshId CreateMeshSlot();
        void RemoveMesh(MeshId id);
        void QueueMesh(MeshId id, GeometryGenerator::MeshData data, MeshLayout layout);
        Batch RecordUploads(const std::shared_ptr<GCommandList>& cmd);
        void MarkSubmitted(Batch batch, UINT64 fence);
        void PublishCompletedUploads(const GCommandQueue& queue);

    private:
        enum class BuiltinTexture { Sky, Seamless, DefaultNormal };

        void LoadStudyTexture(const std::shared_ptr<GCommandList>& cmdList);
        void GenerateMipMaps();
        void BuildMaterials();
        struct Slot {
            ModelVersion current;
            std::uint64_t revision = 0;
        };
        struct Request {
            GeometryGenerator::MeshData data;
            MeshLayout layout;
        };
        struct InFlight {
            Batch batch;
            UINT64 fence;
        };

        std::shared_ptr<GDevice> device_;
        AssetsLoader loader;
        GDescriptor srvHeap;
        std::unordered_map<BuiltinTexture, UINT> textureIndices_;
        std::unordered_map<BuiltinMaterial, UINT> materialIndices_;
        MeshId nextId_ = 1;
        std::unordered_map<MeshId, Slot> slots_;
        std::unordered_map<BuiltinMesh, MeshId> builtinMeshes_;
        std::unordered_map<MeshId, Request> pending_;
        std::deque<InFlight> inFlight_;
    };
}

#endif //MGPU_VOXELS_VOXELASSETS_H
