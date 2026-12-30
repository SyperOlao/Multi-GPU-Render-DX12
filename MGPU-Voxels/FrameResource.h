#pragma once
#include "DirectXBuffers.h"
#include "ShaderBuffersData.h"
#include "DirectXBuffers.h"
#include "Scene/RenderScene.h"
#include "Rendering/GpuMesher.h"
#include "Rendering/WaterSurface.h"
#include "Voxels/Weather.h"
#include "Voxels/SurfaceTile.h"
#include "GModel.h"
#include <vector>

using namespace PEPEngine;
using namespace Graphics;

namespace Common {
    using ColumnMap = std::array<std::uint32_t, Voxels::SurfaceTile::Side * Voxels::SurfaceTile::Side>;
    static_assert(sizeof(ColumnMap) == 64 * 16); // uint4[64] in Default.hlsl

    struct DrawItem {
        std::shared_ptr<GModel> model;
        UINT submesh;
        UINT objectIndex;
        MeshLayout layout;
        RenderLayer layer;
        bool castsShadow;
        bool writesNormals;
        bool inView;
        std::shared_ptr<const Voxels::IndirectMesh> indirect;
        UINT first = 0, count = 0;
    };

    struct FrameResource
    {
        FrameResource(const std::shared_ptr<GDevice>& device, UINT materialCount);
        void EnsureObjectCapacity(const std::shared_ptr<GDevice>& device, UINT count);

        FrameResource& operator=(const FrameResource& rhs) = delete;
        ~FrameResource();

        std::shared_ptr<ConstantUploadBuffer<PassConstants>> passBuffer;
        std::shared_ptr<ConstantUploadBuffer<SsaoConstants>> ssaoBuffer;
        std::shared_ptr<ConstantUploadBuffer<ObjectConstants>> objectBuffer;
        std::shared_ptr<ConstantUploadBuffer<ColumnMap>> columnBuffer;
        bool showColumns = false;
        std::shared_ptr<StructuredUploadBuffer<MaterialConstants>> materialBuffer;
        std::vector<DrawItem> draws;
        std::shared_ptr<StructuredUploadBuffer<Voxels::WaterQuad>> water;
        std::shared_ptr<StructuredUploadBuffer<Voxels::EffectData>> effects;
        std::shared_ptr<StructuredUploadBuffer<Voxels::SnowCap>> snowCover;
        UINT snowCount = 0;
        UINT waterCount = 0;
        UINT64 fenceValue = 0;
        bool hasShadowLight = false;
        unsigned mainChunks = 0;
        unsigned voxelDraws = 0;
        std::size_t mainQuads = 0;
    };
}
