//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "Enums.h"
#include "d3dUtil.h"
#include "GraphicPSO.h"
#include "GShader.h"
#include "GRootSignature.h"
#include <unordered_map>
#include <vector>
#ifndef MGPU_VOXELS_VOXELPIPELINES_H
#define MGPU_VOXELS_VOXELPIPELINES_H

namespace Common {
    using namespace PEPEngine::Graphics;

    class VoxelPipelines {
    public:
        void Initialize(const std::shared_ptr<GDevice> &device, UINT textureCount);

        GRootSignature &MainRoot() const;

        GraphicPSO &Get(RenderMode mode) const;

        GraphicPSO &VoxelSurface(RenderMode mode, bool grid) const;
        GraphicPSO &Indirect(RenderMode mode, bool grid) const;
        GraphicPSO &SnowCover(RenderMode mode) const {
            return mode==RenderMode::DrawNormalsOpaque ? *snowNormalsPSO : *snowCoverPSO;
        }

    private:
        void BuildShadersAndInputLayout();

        void BuildRootSignature(UINT textureCount);

        void BuildSsaoRootSignature();

        void BuildPSOs();

        std::shared_ptr<GDevice> device_;
        std::unique_ptr<GRootSignature> rootSignature;
        std::unique_ptr<GRootSignature> ssaoRootSignature;
        std::unordered_map<ShaderId, std::unique_ptr<GShader>> shaders;
        std::unordered_map<RenderMode, std::unique_ptr<GraphicPSO> > psos;
        std::unique_ptr<GraphicPSO> voxelPSO;
        std::unique_ptr<GraphicPSO> voxelGridPSO;
        std::unordered_map<RenderMode, std::unique_ptr<GraphicPSO>> indirectPSOs;
        std::unique_ptr<GraphicPSO> indirectGridPSO;
        std::unordered_map<RenderMode, std::unique_ptr<GraphicPSO>> leafPSOs;
        std::unique_ptr<GraphicPSO> leafGridPSO, indirectLeafGridPSO;
        std::unique_ptr<GraphicPSO> waterPSO, waterGridPSO;
        std::unique_ptr<GraphicPSO> snowCoverPSO, snowNormalsPSO;
        std::vector<D3D12_INPUT_ELEMENT_DESC> voxelInputLayout;
        std::vector<D3D12_INPUT_ELEMENT_DESC> defaultInputLayout;
        std::vector<D3D12_INPUT_ELEMENT_DESC> treeSpriteInputLayout;
    };
}


#endif //MGPU_VOXELS_VOXELPIPELINES_H
