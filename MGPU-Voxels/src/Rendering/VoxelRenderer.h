//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "FrameRing.h"
#include "RenderTargets.h"
#include "VoxelPipelines.h"
#include "Assets/VoxelAssets.h"
#include "GameTimer.h"
#ifndef MGPU_VOXELS_VOXELRENDERER_H
#define MGPU_VOXELS_VOXELRENDERER_H


namespace Common {
    enum class DebugView {
        None,
        ShadowMap,
        Ssao
    };
    struct DebugOptions {
        DebugView view = DebugView::None;
        bool showVoxelGrid = false;
    };

    class VoxelRenderer {
        using Commands = std::shared_ptr<GCommandList>;

    public:
        void Initialize(const std::shared_ptr<GDevice>& device, const Commands& cmd, Window& window,
                        VoxelAssets& assets);
        void Resize(Window& window);
        void PrepareFrame(FrameResource& frame, const RenderScene& scene, VoxelAssets& assets,
                          const GameTimer& timer, const DebugOptions& debug);
        void RecordFrame(const Commands& cmd, FrameResource& frame, VoxelAssets& assets, Window& window,
                         const DebugOptions& debug);

    private:
        void PrepareObjects(FrameResource& frame, const RenderScene& scene, VoxelAssets& assets);
        Matrix PrepareShadow(FrameResource& frame, const RenderScene& scene) const;
        void PrepareSsao(FrameResource& frame, const Matrix& projection) const;
        void BindScene(const Commands& cmd, FrameResource& frame, VoxelAssets& assets, UINT pass) const;
        void DrawLayer(const Commands& cmd, FrameResource& frame, RenderLayer layer, RenderMode mode,
                       bool grid = false) const;
        void RecordShadow(const Commands& cmd, FrameResource& frame, VoxelAssets& assets) const;
        void RecordNormalsAndSsao(const Commands& cmd, FrameResource& frame, VoxelAssets& assets) const;
        void RecordMain(const Commands& cmd, FrameResource& frame, VoxelAssets& assets,
                        const DebugOptions& debug);
        void RecordOutput(const Commands& cmd, Window& window);
        std::shared_ptr<GDevice> device_;
        VoxelPipelines pipelines_;
        RenderTargets targets_;
        std::shared_ptr<GModel> quad_;
    };
}

#endif //MGPU_VOXELS_VOXELRENDERER_H