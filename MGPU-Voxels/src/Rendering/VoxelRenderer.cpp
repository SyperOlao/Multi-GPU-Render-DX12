//
// Created by SyperOlao on 15.12.2026.
//

#include "VoxelRenderer.h"
#include "GMesh.h"
#include "Material.h"
#include <algorithm>
#include <cmath>

namespace Common {
namespace {
const Matrix toTexture(0.5f, 0, 0, 0, 0, -0.5f, 0, 0, 0, 0, 1, 0, 0.5f, 0.5f, 0, 1);

PassConstants MakePass(const Matrix& view, const Matrix& projection, const Vector3& eye, float nearZ,
                       const float farZ, const float width, const float height) {
    PassConstants pass{};
    const auto vp = view * projection;
    pass.View = view.Transpose();
    pass.InvView = view.Invert().Transpose();
    pass.Proj = projection.Transpose();
    pass.InvProj = projection.Invert().Transpose();
    pass.ViewProj = vp.Transpose();
    pass.InvViewProj = vp.Invert().Transpose();
    pass.ViewProjTex = (vp * toTexture).Transpose();
    pass.EyePosW = eye;
    pass.RenderTargetSize = Vector2(width, height);
    pass.InvRenderTargetSize = Vector2(1.0f / width, 1.0f / height);
    pass.NearZ = nearZ;
    pass.FarZ = farZ;
    return pass;
}
}

void VoxelRenderer::Initialize(const std::shared_ptr<GDevice>& device, const Commands& cmd, Window& window,
                               VoxelAssets& assets) {
    device_ = device;
    targets_.Initialize(device, cmd, window);
    pipelines_.Initialize(device, assets.TextureCount());
    targets_.ssao->SetPipelineData(pipelines_.Get(RenderMode::Ssao), pipelines_.Get(RenderMode::SsaoBlur));
    quad_ = assets.ResolveMesh(assets.FindMesh(BuiltinMesh::Quad)).model;
}

void VoxelRenderer::Resize(Window& window) {
    targets_.Resize(window);
}

void VoxelRenderer::PrepareObjects(FrameResource& frame, const RenderScene& scene, VoxelAssets& assets) {
    std::vector<ObjectConstants> constants;
    for (const auto& item : scene.items) {
        const auto& desc = item.renderable;
        auto version = assets.ResolveMesh(desc.mesh);
        const auto& model = version.model;
        if (!model)
            continue;

        ObjectConstants data{};
        data.World = (item.world * model->scaleMatrix).Transpose();
        data.TextureTransform = item.textureTransform.Transpose();
        for (UINT i = 0; i < model->GetMeshesCount(); ++i) {
            if (desc.materialOverride)
                data.MaterialIndex = *desc.materialOverride;
            else if (auto material = model->GetMeshMaterial(i))
                data.MaterialIndex = material->GetIndex();
            else
                data.MaterialIndex = assets.MaterialIndex(BuiltinMaterial::Seamless);

            const auto index = static_cast<UINT>(constants.size());
            constants.push_back(data);
            frame.draws.push_back(
                {model, i, index, version.layout, desc.layer, desc.castsShadow, desc.writesNormals});
        }
    }
    frame.EnsureObjectCapacity(device_, static_cast<UINT>(constants.size()));
    for (UINT i = 0; i < constants.size(); ++i)
        frame.objectBuffer->CopyData(i, constants[i]);
}

Matrix VoxelRenderer::PrepareShadow(FrameResource& frame, const RenderScene& scene) const {
    frame.hasShadowLight = scene.hasShadowLight;
    if (!frame.hasShadowLight)
        return Matrix::Identity;
    const auto direction = scene.directionalLights.front().Direction;
    const Vector3 center(scene.shadowBounds.Center);
    const auto radius = scene.shadowBounds.Radius;
    const Vector3 eye = center - 2.0f * radius * direction;
    const auto up = std::abs(direction.y) > 0.999f ? Vector3::Right : Vector3::Up;
    const Matrix view = DirectX::XMMatrixLookAtLH(eye, center, up);
    const auto c = Vector3::Transform(center, view);
    const Matrix projection = DirectX::XMMatrixOrthographicOffCenterLH(
        c.x - radius, c.x + radius, c.y - radius, c.y + radius, c.z - radius, c.z + radius);
    const auto pass =
        MakePass(view, projection, eye, c.z - radius, c.z + radius,
                 static_cast<float>(targets_.shadow->Width()), static_cast<float>(targets_.shadow->Height()));
    frame.passBuffer->CopyData(1, pass);
    return view * projection * toTexture;
}

void VoxelRenderer::PrepareSsao(FrameResource& frame, const Matrix& projection) const {
    auto& ao = *targets_.ssao;
    SsaoConstants data{};
    data.Proj = projection.Transpose();
    data.InvProj = projection.Invert().Transpose();
    data.ProjTex = (projection * toTexture).Transpose();
    ao.GetOffsetVectors(data.OffsetVectors);
    auto weights = ao.CalcGaussWeights(2.5f);
    weights.resize(12, 0.0f);
    for (int i = 0; i < 3; ++i)
        data.BlurWeights[i] = Vector4(weights.data() + 4 * i);
    data.InvRenderTargetSize =
        Vector2(1.0f / std::max(1u, ao.SsaoMapWidth()), 1.0f / std::max(1u, ao.SsaoMapHeight()));
    data.OcclusionRadius = 0.5f;
    data.OcclusionFadeStart = 0.2f;
    data.OcclusionFadeEnd = 1.0f;
    data.SurfaceEpsilon = 0.05f;
    frame.ssaoBuffer->CopyData(0, data);
}

void VoxelRenderer::PrepareFrame(FrameResource& frame, const RenderScene& scene, VoxelAssets& assets,
                                 const GameTimer& timer, const DebugOptions& debug) {
    const auto& camera = scene.camera.value();
    assets.CopyMaterialConstants(frame);
    PrepareObjects(frame, scene, assets);
    const auto shadowTransform = PrepareShadow(frame, scene);
    auto pass = MakePass(camera.view, camera.projection, camera.position, camera.nearZ, camera.farZ,
                         targets_.viewport.Width, targets_.viewport.Height);
    pass.ShadowTransform = shadowTransform.Transpose();
    pass.debugMap = static_cast<float>(debug.view);
    pass.TotalTime = timer.TotalTime();
    pass.DeltaTime = timer.DeltaTime();
    pass.AmbientLight = Vector4(0.25f, 0.25f, 0.35f, 1);
    for (auto& light : pass.Lights)
        light.Strength = Vector3::Zero;
    std::copy(scene.directionalLights.begin(), scene.directionalLights.end(), pass.Lights);
    frame.passBuffer->CopyData(0, pass);
    PrepareSsao(frame, camera.projection);
}

void VoxelRenderer::BindScene(const Commands& cmd, FrameResource& frame, VoxelAssets& assets, UINT pass) const {
    cmd->SetRootSignature(pipelines_.MainRoot());
    cmd->SetDescriptorsHeap(assets.Textures());
    cmd->SetRootShaderResourceView(StandardShaderSlot::MaterialData, *frame.materialBuffer);
    cmd->SetRootConstantBufferView(StandardShaderSlot::CameraData, *frame.passBuffer, pass);
    cmd->SetRootDescriptorTable(StandardShaderSlot::TexturesMap, assets.Textures());
}

void VoxelRenderer::DrawLayer(const Commands& cmd, FrameResource& frame, RenderLayer layer, RenderMode mode,
                              bool grid) const {
    const bool shadow = mode == RenderMode::ShadowMapOpaque || mode == RenderMode::ShadowMapOpaqueDrop;
    const bool normals = mode == RenderMode::DrawNormalsOpaque || mode == RenderMode::DrawNormalsOpaqueDrop;
    for (const auto& item : frame.draws) {
        if (item.layer != layer)
            continue;
        if (shadow && !item.castsShadow)
            continue;
        if (normals && !item.writesNormals)
            continue;
        const bool outlines = grid && item.layout == MeshLayout::VoxelQuads;
        cmd->SetPipelineState(outlines ? pipelines_.VoxelGrid() : pipelines_.Get(mode));
        cmd->SetRootConstantBufferView(StandardShaderSlot::ObjectData, *frame.objectBuffer, item.objectIndex);
        item.model->GetMesh(item.submesh)->Draw(cmd);
    }
}

void VoxelRenderer::RecordShadow(const Commands& cmd, FrameResource& frame, VoxelAssets& assets) const {
    auto& map = *targets_.shadow;
    map.PopulatePreRenderCommands(cmd);
    if (frame.hasShadowLight) {
        BindScene(cmd, frame, assets, 1);
        DrawLayer(cmd, frame, RenderLayer::Opaque, RenderMode::ShadowMapOpaque);
        DrawLayer(cmd, frame, RenderLayer::AlphaCutout, RenderMode::ShadowMapOpaqueDrop);
    }
    cmd->TransitionBarrier(map.GetTexture(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->FlushResourceBarriers();
}

void VoxelRenderer::RecordNormalsAndSsao(const Commands& cmd, FrameResource& frame, VoxelAssets& assets) const {
    auto& ao = *targets_.ssao;
    cmd->SetViewports(&targets_.viewport, 1);
    cmd->SetScissorRects(&targets_.rect, 1);
    cmd->TransitionBarrier(ao.NormalMap(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->TransitionBarrier(ao.NormalDepthMap(), D3D12_RESOURCE_STATE_DEPTH_WRITE);
    cmd->FlushResourceBarriers();
    float clear[] = {0, 0, 1, 0};
    cmd->ClearRenderTarget(ao.NormalMapRtv(), 0, clear);
    cmd->ClearDepthStencil(ao.NormalMapDSV(), 0, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0);
    cmd->SetRenderTargets(1, ao.NormalMapRtv(), 0, ao.NormalMapDSV());
    BindScene(cmd, frame, assets, 0);
    DrawLayer(cmd, frame, RenderLayer::Opaque, RenderMode::DrawNormalsOpaque);
    DrawLayer(cmd, frame, RenderLayer::AlphaCutout, RenderMode::DrawNormalsOpaqueDrop);
    cmd->TransitionBarrier(ao.NormalMap(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->TransitionBarrier(ao.NormalDepthMap(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->FlushResourceBarriers();
    ao.ComputeSsao(cmd, frame.ssaoBuffer, 3);
}

void VoxelRenderer::RecordMain(const Commands& cmd, FrameResource& frame, VoxelAssets& assets,
                               const DebugOptions& debug) {
    auto& color = *targets_.ssaa;
    auto viewport = color.GetViewPort();
    auto rect = color.GetRect();
    cmd->SetViewports(&viewport, 1);
    cmd->SetScissorRects(&rect, 1);
    cmd->TransitionBarrier(color.GetRenderTarget(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->TransitionBarrier(color.GetDepthMap(), D3D12_RESOURCE_STATE_DEPTH_WRITE);
    cmd->FlushResourceBarriers();
    cmd->ClearRenderTarget(color.GetRTV());
    cmd->ClearDepthStencil(color.GetDSV(), 0, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0);
    cmd->SetRenderTargets(1, color.GetRTV(), 0, color.GetDSV());

    BindScene(cmd, frame, assets, 0);
    auto* shadow = targets_.shadow->GetSrv();
    auto* ambient = targets_.ssao->AmbientMapSrv();
    cmd->SetRootDescriptorTable(StandardShaderSlot::SkyMap, assets.Textures(), assets.SkyIndex());
    cmd->SetRootDescriptorTable(StandardShaderSlot::ShadowMap, shadow);
    cmd->SetRootDescriptorTable(StandardShaderSlot::AmbientMap, ambient);
    DrawLayer(cmd, frame, RenderLayer::Sky, RenderMode::SkyBox);
    DrawLayer(cmd, frame, RenderLayer::Opaque, RenderMode::Opaque, debug.showVoxelGrid);
    DrawLayer(cmd, frame, RenderLayer::AlphaCutout, RenderMode::OpaqueAlphaDrop);
    DrawLayer(cmd, frame, RenderLayer::Transparent, RenderMode::Transparent);

    if (debug.view != DebugView::None) {
        auto* map = debug.view == DebugView::ShadowMap ? shadow : ambient;
        cmd->SetRootDescriptorTable(StandardShaderSlot::AmbientMap, map);
        cmd->SetPipelineState(pipelines_.Get(RenderMode::Debug));
        quad_->Draw(cmd);
    }
    cmd->TransitionBarrier(color.GetRenderTarget(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->TransitionBarrier(color.GetDepthMap(), D3D12_RESOURCE_STATE_DEPTH_READ);
    cmd->FlushResourceBarriers();
}

void VoxelRenderer::RecordOutput(const Commands& cmd, Window& window) {
    auto& buffer = window.GetCurrentBackBuffer();
    const auto index = window.GetCurrentBackBufferIndex();
    cmd->SetViewports(&targets_.viewport, 1);
    cmd->SetScissorRects(&targets_.rect, 1);
    cmd->TransitionBarrier(buffer, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->FlushResourceBarriers();
    cmd->ClearRenderTarget(&targets_.backBufferRtvs, index);
    cmd->SetRenderTargets(1, &targets_.backBufferRtvs, index);
    cmd->SetPipelineState(pipelines_.Get(RenderMode::Quad));
    cmd->SetDescriptorsHeap(targets_.ssaa->GetSRV());
    cmd->SetRootDescriptorTable(StandardShaderSlot::AmbientMap, targets_.ssaa->GetSRV());
    quad_->Draw(cmd);
    cmd->TransitionBarrier(buffer, D3D12_RESOURCE_STATE_PRESENT);
    cmd->FlushResourceBarriers();
}

void VoxelRenderer::RecordFrame(const Commands& cmd, FrameResource& frame, VoxelAssets& assets,
                                Window& window, const DebugOptions& debug) {
    RecordShadow(cmd, frame, assets);
    RecordNormalsAndSsao(cmd, frame, assets);
    RecordMain(cmd, frame, assets, debug);
    RecordOutput(cmd, window);
}
}
