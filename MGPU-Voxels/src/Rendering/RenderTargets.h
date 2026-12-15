//
// Created by SyperOlao on 15.12.2026.
//

#ifndef MGPU_VOXELS_RENDERTARGETS_H
#define MGPU_VOXELS_RENDERTARGETS_H
#pragma once
#include "Window.h"
#include "ShadowMap.h"
#include "SSAA.h"
#include "SSAO.h"

namespace Common {
    struct RenderTargets {
        void Initialize(const std::shared_ptr<GDevice>& device, const std::shared_ptr<GCommandList>& cmd,
                        Window& window);
        void Resize(Window& window);
        std::unique_ptr<ShadowMap> shadow;
        std::unique_ptr<SSAO> ssao;
        std::unique_ptr<SSAA> ssaa;
        GDescriptor backBufferRtvs;
        D3D12_VIEWPORT viewport{};
        D3D12_RECT rect{};
    };
}

#endif //MGPU_VOXELS_RENDERTARGETS_H