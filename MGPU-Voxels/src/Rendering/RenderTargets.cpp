//
// Created by SyperOlao on 15.12.2026.
//

#include "RenderTargets.h"
#include "GDevice.h"

namespace Common {
    void RenderTargets::Initialize(const std::shared_ptr<GDevice>& device,
                                   const std::shared_ptr<GCommandList>& cmd, Window& window) {
        const auto width = window.GetClientWidth();
        const auto height = window.GetClientHeight();
        shadow = std::make_unique<ShadowMap>(device, 4096, 4096);
        ssao = std::make_unique<SSAO>(device, cmd, width, height);
        ssaa = std::make_unique<SSAA>(device, 1, width, height);
        backBufferRtvs = device->AllocateDescriptors(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, globalCountFrameResources);
        Resize(window);
    }

    void RenderTargets::Resize(Window& window) {
        const int width = window.GetClientWidth();
        const int height = window.GetClientHeight();
        viewport = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        rect = {0, 0, width, height};

        D3D12_RENDER_TARGET_VIEW_DESC desc{};
        desc.Format = GetSRGBFormat(BackBufferFormat);
        desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        for (UINT i = 0; i < globalCountFrameResources; ++i)
            window.GetBackBuffer(i).CreateRenderTargetView(&desc, &backBufferRtvs, i);

        ssao->OnResize(width, height);
        ssao->RebuildDescriptors();
        ssaa->OnResize(width, height);
    }
}