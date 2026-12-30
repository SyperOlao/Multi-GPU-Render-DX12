//
// Created by SyperOlao on 15.12.2026.
//

#include "VoxelPipelines.h"
#include "Voxels/BlockRegistry.h"
#include "GDevice.h"
#include "SSAO.h"
#include "ShaderBuffersData.h"
#include <cstddef>
#include "d3dx12.h"
#include <array>

namespace Common {
    void VoxelPipelines::Initialize(const std::shared_ptr<GDevice> &device, UINT textureCount) {
        device_ = device;
        BuildShadersAndInputLayout();
        BuildRootSignature(textureCount);
        BuildSsaoRootSignature();
        BuildPSOs();
    }

    GRootSignature &VoxelPipelines::MainRoot() const {
        return *rootSignature;
    }

    GraphicPSO &VoxelPipelines::Get(RenderMode mode) const {
        return *psos.at(mode);
    }

    GraphicPSO &VoxelPipelines::VoxelSurface(RenderMode mode, bool grid) const {
        if (mode == RenderMode::Transparent) return grid ? *waterGridPSO : *waterPSO;
        if (mode == RenderMode::Opaque) return grid ? *voxelGridPSO : *voxelPSO;
        if (mode == RenderMode::OpaqueAlphaDrop && grid) return *leafGridPSO;
        const auto leaf = leafPSOs.find(mode);
        return leaf != leafPSOs.end() ? *leaf->second : Get(mode);
    }

    GraphicPSO &VoxelPipelines::Indirect(RenderMode mode, bool grid) const {
        if (mode == RenderMode::OpaqueAlphaDrop && grid) return *indirectLeafGridPSO;
        return grid ? *indirectGridPSO : *indirectPSOs.at(mode);
    }

    void VoxelPipelines::BuildShadersAndInputLayout() {
        constexpr D3D_SHADER_MACRO defines[] = {"FOG", "1", nullptr, nullptr};

        constexpr D3D_SHADER_MACRO alphaTestDefines[] = {"FOG", "1", "ALPHA_TEST", "1", nullptr, nullptr};

        shaders[ShaderId::StandardVS] =
                std::move(std::make_unique<GShader>(L"Shaders\\Default.hlsl", VertexShader, nullptr, "VS", "vs_5_1"));
        shaders[ShaderId::AlphaDropPS] = std::move(
            std::make_unique<GShader>(L"Shaders\\Default.hlsl", PixelShader, alphaTestDefines, "PS", "ps_5_1"));
        shaders[ShaderId::ShadowVS] =
                std::move(std::make_unique<GShader>(L"Shaders\\Shadows.hlsl", VertexShader, nullptr, "VS", "vs_5_1"));
        shaders[ShaderId::ShadowOpaquePS] =
                std::move(std::make_unique<GShader>(L"Shaders\\Shadows.hlsl", PixelShader, nullptr, "PS", "ps_5_1"));
        shaders[ShaderId::ShadowOpaqueDropPS] = std::move(
            std::make_unique<GShader>(L"Shaders\\Shadows.hlsl", PixelShader, alphaTestDefines, "PS", "ps_5_1"));
        shaders[ShaderId::OpaquePS] =
                std::move(std::make_unique<GShader>(L"Shaders\\Default.hlsl", PixelShader, defines, "PS", "ps_5_1"));
        shaders[ShaderId::SkyBoxVS] = std::move(std::make_unique<GShader>(L"Shaders\\SkyBoxShader.hlsl", VertexShader,
                                                                      defines, "SKYMAP_VS", "vs_5_1"));
        shaders[ShaderId::SkyBoxPS] = std::move(std::make_unique<GShader>(L"Shaders\\SkyBoxShader.hlsl", PixelShader,
                                                                     defines, "SKYMAP_PS", "ps_5_1"));

        shaders[ShaderId::TreeSpriteVS] = std::move(
            std::make_unique<GShader>(L"Shaders\\TreeSprite.hlsl", VertexShader, nullptr, "VS", "vs_5_1"));
        shaders[ShaderId::TreeSpriteGS] = std::move(
            std::make_unique<GShader>(L"Shaders\\TreeSprite.hlsl", GeometryShader, nullptr, "GS", "gs_5_1"));
        shaders[ShaderId::TreeSpritePS] = std::move(std::make_unique<GShader>(L"Shaders\\TreeSprite.hlsl", PixelShader,
                                                                      alphaTestDefines, "PS", "ps_5_1"));

        shaders[ShaderId::DrawNormalsVS] = std::move(
            std::make_unique<GShader>(L"Shaders\\DrawNormals.hlsl", VertexShader, nullptr, "VS", "vs_5_1"));
        shaders[ShaderId::DrawNormalsPS] = std::move(
            std::make_unique<GShader>(L"Shaders\\DrawNormals.hlsl", PixelShader, nullptr, "PS", "ps_5_1"));
        shaders[ShaderId::DrawNormalsAlphaDropPS] = std::move(std::make_unique<GShader>(
            L"Shaders\\DrawNormals.hlsl", PixelShader, alphaTestDefines, "PS", "ps_5_1"));

        shaders[ShaderId::SsaoVS] =
                std::move(std::make_unique<GShader>(L"Shaders\\Ssao.hlsl", VertexShader, nullptr, "VS", "vs_5_1"));
        shaders[ShaderId::SsaoPS] =
                std::make_unique<GShader>(L"Shaders\\VoxelSsao.hlsl", PixelShader, nullptr, "VoxelSsaoPS", "ps_5_1");

        shaders[ShaderId::SsaoBlurVS] = std::move(
            std::make_unique<GShader>(L"Shaders\\SsaoBlur.hlsl", VertexShader, nullptr, "VS", "vs_5_1"));
        shaders[ShaderId::SsaoBlurPS] =
                std::move(std::make_unique<GShader>(L"Shaders\\SsaoBlur.hlsl", PixelShader, nullptr, "PS", "ps_5_1"));

        shaders[ShaderId::QuadVS] =
                std::move(std::make_unique<GShader>(L"Shaders\\Quad.hlsl", VertexShader, nullptr, "VS", "vs_5_1"));
        shaders[ShaderId::QuadPS] =
                std::move(std::make_unique<GShader>(L"Shaders\\Quad.hlsl", PixelShader, nullptr, "PS", "ps_5_1"));
        const auto tileId = [](Voxels::Tile id) { return std::to_string(static_cast<unsigned>(id)); };
        const auto grassSide = tileId(Voxels::Tile::GrassSide);
        const auto snowSide = tileId(Voxels::Tile::SnowSide);
        const auto rings = tileId(Voxels::Tile::Rings);
        const auto bark = tileId(Voxels::Tile::Bark);
        const D3D_SHADER_MACRO voxelDefines[] = {
            {"VOXEL", "1"}, {"FOG", "1"}, {"GRASS_SIDE_TILE", grassSide.c_str()},
            {"SNOW_SIDE_TILE", snowSide.c_str()}, {"RINGS_TILE", rings.c_str()},
            {"BARK_TILE", bark.c_str()}, {nullptr, nullptr}
        };
        shaders[ShaderId::VoxelVS] =
                std::make_unique<GShader>(L"Shaders\\Default.hlsl", VertexShader, voxelDefines, "VS", "vs_5_1");
        shaders[ShaderId::VoxelPS] =
                std::make_unique<GShader>(L"Shaders\\Default.hlsl", PixelShader, voxelDefines, "PS", "ps_5_1");
        shaders[ShaderId::VoxelGridVS] =
                std::make_unique<GShader>(L"Shaders\\Default.hlsl", VertexShader, voxelDefines, "GridVS", "vs_5_1");
        shaders[ShaderId::VoxelGridPS] =
                std::make_unique<GShader>(L"Shaders\\Default.hlsl", PixelShader, voxelDefines, "GridPS", "ps_5_1");
        static constexpr D3D_SHADER_MACRO mainVS[] = {{"VOXEL_MAIN", "1"}, {nullptr, nullptr}};
        static constexpr D3D_SHADER_MACRO gridVS[] = {{"VOXEL_GRID", "1"}, {nullptr, nullptr}};
        static constexpr D3D_SHADER_MACRO shadowVS[] = {{"VOXEL_SHADOW", "1"}, {nullptr, nullptr}};
        static constexpr D3D_SHADER_MACRO normalsVS[] = {{"VOXEL_NORMALS", "1"}, {nullptr, nullptr}};
        const auto indirectVS = [&](ShaderId id, const D3D_SHADER_MACRO* macros) {
            shaders[id] = std::make_unique<GShader>(L"Shaders\\VoxelIndirect.hlsl", VertexShader, macros,
                                                    "IndirectVS", "vs_5_1");
        };
        indirectVS(ShaderId::IndirectVS, mainVS);
        indirectVS(ShaderId::IndirectGridVS, gridVS);
        indirectVS(ShaderId::IndirectShadowVS, shadowVS);
        indirectVS(ShaderId::IndirectNormalsVS, normalsVS);
        const auto layer = tileId(Voxels::Tile::Leaves);
        const D3D_SHADER_MACRO leaf[] = {{"VOXEL","1"}, {"FOG","1"}, {"LEAF_TILE",layer.c_str()}, {nullptr,nullptr}};
        const auto leafPS = [&](ShaderId id, const wchar_t* path, const char* entry = "PS") {
            shaders[id] = std::make_unique<GShader>(path,PixelShader,leaf,entry,"ps_5_1");
        };
        leafPS(ShaderId::LeafPS,L"Shaders\\Default.hlsl");
        leafPS(ShaderId::LeafGridPS,L"Shaders\\Default.hlsl","GridPS");
        leafPS(ShaderId::LeafShadowPS,L"Shaders\\Shadows.hlsl");
        leafPS(ShaderId::LeafNormalsPS,L"Shaders\\DrawNormals.hlsl");
        const auto water = L"Shaders\\VoxelWater.hlsl";
        const auto waterTile = tileId(Voxels::Tile::Water);
        const D3D_SHADER_MACRO waterMacros[] = {{"WATER_TILE",waterTile.c_str()}, {nullptr,nullptr}};
        shaders[ShaderId::WaterVS] = std::make_unique<GShader>(water,VertexShader,waterMacros,"VS","vs_5_1");
        shaders[ShaderId::WaterPS] = std::make_unique<GShader>(water,PixelShader,waterMacros,"PS","ps_5_1");
        shaders[ShaderId::WaterGridPS] = std::make_unique<GShader>(water,PixelShader,waterMacros,"GridPS","ps_5_1");
        const auto cover = L"Shaders\\SnowCover.hlsl";
        const auto snowTile = tileId(Voxels::Tile::Snow);
        const D3D_SHADER_MACRO snowMacros[] = {{"SNOW_TILE",snowTile.c_str()}, {nullptr,nullptr}};
        shaders[ShaderId::SnowCoverVS] = std::make_unique<GShader>(cover,VertexShader,snowMacros,"VS","vs_5_1");
        shaders[ShaderId::SnowCoverPS] = std::make_unique<GShader>(cover,PixelShader,snowMacros,"PS","ps_5_1");
        shaders[ShaderId::SnowNormalsPS] = std::make_unique<GShader>(cover,PixelShader,snowMacros,"NormalsPS","ps_5_1");
        for (auto &&pair: shaders) {
            pair.second->LoadAndCompile();
        }

        defaultInputLayout = {
            {
                "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT,
                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
            },
            {
                "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT,
                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
            },
            {
                "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT,
                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
            },
            {
                "TANGENT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT,
                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
            },
        };

        // VoxelMesher stores one slice index instead of a tangent in the shared vertex stride.
        voxelInputLayout = defaultInputLayout;
        voxelInputLayout.back() = {
            "TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, offsetof(Vertex, TangentU),
            D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
        };

        treeSpriteInputLayout = {
            {
                "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT,
                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
            },
            {
                "SIZE", 0, DXGI_FORMAT_R32G32_FLOAT, 0, D3D12_APPEND_ALIGNED_ELEMENT,
                D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0
            },
        };
    }

    void VoxelPipelines::BuildRootSignature(const UINT textureCount) {
        rootSignature = std::make_unique<GRootSignature>();

        CD3DX12_DESCRIPTOR_RANGE texParam[5];
        texParam[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, StandardShaderSlot::SkyMap - 3, 0); // SkyMap
        texParam[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, StandardShaderSlot::ShadowMap - 3, 0); // ShadowMap
        texParam[2].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, StandardShaderSlot::AmbientMap - 3, 0); // SsaoMap
        texParam[3].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, textureCount, StandardShaderSlot::TexturesMap - 3, 0);

        texParam[4].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 2); // Block textures, t0 space2

        rootSignature->AddConstantBufferParameter(0);
        rootSignature->AddConstantBufferParameter(1);
        rootSignature->AddShaderResourceView(0, 1);
        rootSignature->AddDescriptorParameter(&texParam[0], 1, D3D12_SHADER_VISIBILITY_PIXEL);
        rootSignature->AddDescriptorParameter(&texParam[1], 1, D3D12_SHADER_VISIBILITY_PIXEL);
        rootSignature->AddDescriptorParameter(&texParam[2], 1, D3D12_SHADER_VISIBILITY_PIXEL);
        rootSignature->AddDescriptorParameter(&texParam[3], 1, D3D12_SHADER_VISIBILITY_PIXEL);
        rootSignature->AddDescriptorParameter(&texParam[4], 1, D3D12_SHADER_VISIBILITY_PIXEL);
        rootSignature->AddShaderResourceView(0, 3, D3D12_SHADER_VISIBILITY_VERTEX); // Packed quads
        rootSignature->AddConstantBufferParameter(2, 2, D3D12_SHADER_VISIBILITY_PIXEL); // Terrain maps
        rootSignature->AddShaderResourceView(1, 3, D3D12_SHADER_VISIBILITY_VERTEX); // Weather

        rootSignature->Initialize(device_);
    }

    void VoxelPipelines::BuildSsaoRootSignature() {
        ssaoRootSignature = std::make_unique<GRootSignature>();

        CD3DX12_DESCRIPTOR_RANGE texTable0;
        texTable0.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0);

        CD3DX12_DESCRIPTOR_RANGE texTable1;
        texTable1.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2, 0);

        ssaoRootSignature->AddConstantBufferParameter(0);
        ssaoRootSignature->AddConstantParameter(1, 1);
        ssaoRootSignature->AddDescriptorParameter(&texTable0, 1, D3D12_SHADER_VISIBILITY_PIXEL);
        ssaoRootSignature->AddDescriptorParameter(&texTable1, 1, D3D12_SHADER_VISIBILITY_PIXEL);

        const CD3DX12_STATIC_SAMPLER_DESC pointClamp(0, // shaderRegister
                                                     D3D12_FILTER_MIN_MAG_MIP_POINT, // filter
                                                     D3D12_TEXTURE_ADDRESS_MODE_CLAMP, // addressU
                                                     D3D12_TEXTURE_ADDRESS_MODE_CLAMP, // addressV
                                                     D3D12_TEXTURE_ADDRESS_MODE_CLAMP); // addressW

        const CD3DX12_STATIC_SAMPLER_DESC linearClamp(1, // shaderRegister
                                                      D3D12_FILTER_MIN_MAG_MIP_LINEAR, // filter
                                                      D3D12_TEXTURE_ADDRESS_MODE_CLAMP, // addressU
                                                      D3D12_TEXTURE_ADDRESS_MODE_CLAMP, // addressV
                                                      D3D12_TEXTURE_ADDRESS_MODE_CLAMP); // addressW

        const CD3DX12_STATIC_SAMPLER_DESC depthMapSam(2, // shaderRegister
                                                      D3D12_FILTER_MIN_MAG_MIP_LINEAR, // filter
                                                      D3D12_TEXTURE_ADDRESS_MODE_BORDER, // addressU
                                                      D3D12_TEXTURE_ADDRESS_MODE_BORDER, // addressV
                                                      D3D12_TEXTURE_ADDRESS_MODE_BORDER, // addressW
                                                      0.0f, 0, D3D12_COMPARISON_FUNC_LESS_EQUAL,
                                                      D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE);

        const CD3DX12_STATIC_SAMPLER_DESC linearWrap(3, // shaderRegister
                                                     D3D12_FILTER_MIN_MAG_MIP_LINEAR, // filter
                                                     D3D12_TEXTURE_ADDRESS_MODE_WRAP, // addressU
                                                     D3D12_TEXTURE_ADDRESS_MODE_WRAP, // addressV
                                                     D3D12_TEXTURE_ADDRESS_MODE_WRAP); // addressW

        std::array<CD3DX12_STATIC_SAMPLER_DESC, 4> staticSamplers = {
            pointClamp, linearClamp, depthMapSam,
            linearWrap
        };

        for (auto &&sampler: staticSamplers) {
            ssaoRootSignature->AddStaticSampler(sampler);
        }

        ssaoRootSignature->Initialize(device_);
    }

    void VoxelPipelines::BuildPSOs() {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC basePsoDesc;

        ZeroMemory(&basePsoDesc, sizeof(D3D12_GRAPHICS_PIPELINE_STATE_DESC));
        basePsoDesc.InputLayout = {defaultInputLayout.data(), static_cast<UINT>(defaultInputLayout.size())};
        basePsoDesc.pRootSignature = rootSignature->GetNativeSignature().Get();
        basePsoDesc.VS = shaders.at(ShaderId::StandardVS)->GetShaderResource();
        basePsoDesc.PS = shaders.at(ShaderId::OpaquePS)->GetShaderResource();
        basePsoDesc.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        basePsoDesc.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        basePsoDesc.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        basePsoDesc.SampleMask = UINT_MAX;
        basePsoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        basePsoDesc.NumRenderTargets = 1;
        basePsoDesc.RTVFormats[0] = GetSRGBFormat(BackBufferFormat);
        basePsoDesc.SampleDesc.Count = 1;
        basePsoDesc.SampleDesc.Quality = 0;
        basePsoDesc.DSVFormat = DepthStencilFormat;

        auto depthStencilDesc = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        auto rasterizedDesc = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);

        auto opaquePSO = std::make_unique<GraphicPSO>();
        opaquePSO->SetPsoDesc(basePsoDesc);
        depthStencilDesc = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        opaquePSO->SetDepthStencilState(depthStencilDesc);

        auto voxelDesc = opaquePSO->GetPsoDescription();
        voxelDesc.InputLayout = {voxelInputLayout.data(), static_cast<UINT>(voxelInputLayout.size())};
        voxelDesc.VS = shaders.at(ShaderId::VoxelVS)->GetShaderResource();
        voxelDesc.PS = shaders.at(ShaderId::VoxelPS)->GetShaderResource();
        voxelPSO = std::make_unique<GraphicPSO>();
        voxelPSO->SetPsoDesc(voxelDesc);
        voxelPSO->Initialize(device_);

        auto gridDesc = voxelDesc;
        gridDesc.VS = shaders.at(ShaderId::VoxelGridVS)->GetShaderResource();
        gridDesc.PS = shaders.at(ShaderId::VoxelGridPS)->GetShaderResource();
        voxelGridPSO = std::make_unique<GraphicPSO>();
        voxelGridPSO->SetPsoDesc(gridDesc);
        voxelGridPSO->Initialize(device_);

        auto alphaDropPso = std::make_unique<GraphicPSO>(RenderMode::OpaqueAlphaDrop);
        alphaDropPso->SetPsoDesc(opaquePSO->GetPsoDescription());
        alphaDropPso->SetShader(shaders.at(ShaderId::AlphaDropPS).get());
        rasterizedDesc = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        rasterizedDesc.CullMode = D3D12_CULL_MODE_NONE;
        alphaDropPso->SetRasterizationState(rasterizedDesc);

        auto shadowMapPSO = std::make_unique<GraphicPSO>(RenderMode::ShadowMapOpaque);
        basePsoDesc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        shadowMapPSO->SetPsoDesc(basePsoDesc);
        shadowMapPSO->SetShader(shaders.at(ShaderId::ShadowVS).get());
        shadowMapPSO->SetShader(shaders.at(ShaderId::ShadowOpaquePS).get());
        shadowMapPSO->SetRTVFormat(0, DXGI_FORMAT_UNKNOWN);
        shadowMapPSO->SetRenderTargetsCount(0);

        rasterizedDesc = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        rasterizedDesc.DepthBias = 100000;
        rasterizedDesc.DepthBiasClamp = 0.0f;
        rasterizedDesc.SlopeScaledDepthBias = 1.0f;
        depthStencilDesc = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        depthStencilDesc.StencilEnable = false;
        depthStencilDesc.DepthEnable = true;
        shadowMapPSO->SetDepthStencilState(depthStencilDesc);
        shadowMapPSO->SetRasterizationState(rasterizedDesc);

        auto shadowMapDropPSO = std::make_unique<GraphicPSO>(RenderMode::ShadowMapOpaqueDrop);
        shadowMapDropPSO->SetPsoDesc(shadowMapPSO->GetPsoDescription());
        shadowMapDropPSO->SetShader(shaders.at(ShaderId::ShadowOpaqueDropPS).get());

        auto drawNormalsPso = std::make_unique<GraphicPSO>(RenderMode::DrawNormalsOpaque);
        basePsoDesc.DSVFormat = DepthStencilFormat;
        drawNormalsPso->SetPsoDesc(basePsoDesc);
        drawNormalsPso->SetShader(shaders.at(ShaderId::DrawNormalsVS).get());
        drawNormalsPso->SetShader(shaders.at(ShaderId::DrawNormalsPS).get());
        drawNormalsPso->SetRTVFormat(0, SSAO::NormalMapFormat);
        drawNormalsPso->SetSampleCount(1);
        drawNormalsPso->SetSampleQuality(0);
        drawNormalsPso->SetDSVFormat(DepthStencilFormat);

        // Keep the existing pixel shaders, depth formats and shadow bias.
        // Only vertex fetch differs between a CPU mesh and a GPU quad buffer.
        const auto indirect = [&](const GraphicPSO& source, ShaderId vs) {
            auto desc = source.GetPsoDescription();
            desc.InputLayout = {nullptr, 0};
            desc.VS = shaders.at(vs)->GetShaderResource();
            auto pso = std::make_unique<GraphicPSO>();
            pso->SetPsoDesc(desc);
            pso->Initialize(device_);
            return pso;
        };
        indirectPSOs[RenderMode::Opaque] = indirect(*voxelPSO, ShaderId::IndirectVS);
        indirectGridPSO = indirect(*voxelGridPSO, ShaderId::IndirectGridVS);
        indirectPSOs[RenderMode::ShadowMapOpaque] = indirect(*shadowMapPSO, ShaderId::IndirectShadowVS);
        indirectPSOs[RenderMode::DrawNormalsOpaque] = indirect(*drawNormalsPso, ShaderId::IndirectNormalsVS);

        const auto leaves = [&](const GraphicPSO& source, ShaderId ps) {
            auto desc = source.GetPsoDescription();
            desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            desc.PS = shaders.at(ps)->GetShaderResource();
            auto pso = std::make_unique<GraphicPSO>();
            pso->SetPsoDesc(desc);
            pso->Initialize(device_);
            return pso;
        };
        const auto leafPass = [&](RenderMode mode, const GraphicPSO& source, ShaderId ps, ShaderId vs) {
            leafPSOs[mode] = leaves(source,ps);
            indirectPSOs[mode] = indirect(*leafPSOs.at(mode),vs);
        };
        leafPass(RenderMode::OpaqueAlphaDrop,*voxelPSO,ShaderId::LeafPS,ShaderId::IndirectVS);
        leafPass(RenderMode::ShadowMapOpaqueDrop,*shadowMapPSO,ShaderId::LeafShadowPS,ShaderId::IndirectShadowVS);
        leafPass(RenderMode::DrawNormalsOpaqueDrop,*drawNormalsPso,ShaderId::LeafNormalsPS,ShaderId::IndirectNormalsVS);
        leafGridPSO = leaves(*voxelGridPSO,ShaderId::LeafGridPS);
        indirectLeafGridPSO = indirect(*leafGridPSO,ShaderId::IndirectGridVS);

        auto drawNormalsDropPso = std::make_unique<GraphicPSO>(RenderMode::DrawNormalsOpaqueDrop);
        drawNormalsDropPso->SetPsoDesc(drawNormalsPso->GetPsoDescription());
        drawNormalsDropPso->SetShader(shaders.at(ShaderId::DrawNormalsAlphaDropPS).get());
        rasterizedDesc = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        rasterizedDesc.CullMode = D3D12_CULL_MODE_NONE;
        drawNormalsDropPso->SetRasterizationState(rasterizedDesc);

        auto ssaoPSO = std::make_unique<GraphicPSO>(RenderMode::Ssao);
        ssaoPSO->SetPsoDesc(basePsoDesc);
        ssaoPSO->SetInputLayout({nullptr, 0});
        ssaoPSO->SetRootSignature(*ssaoRootSignature.get());
        ssaoPSO->SetShader(shaders.at(ShaderId::SsaoVS).get());
        ssaoPSO->SetShader(shaders.at(ShaderId::SsaoPS).get());
        ssaoPSO->SetRTVFormat(0, SSAO::AmbientMapFormat);
        ssaoPSO->SetSampleCount(1);
        ssaoPSO->SetSampleQuality(0);
        ssaoPSO->SetDSVFormat(DXGI_FORMAT_UNKNOWN);
        depthStencilDesc = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        depthStencilDesc.DepthEnable = false;
        depthStencilDesc.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        ssaoPSO->SetDepthStencilState(depthStencilDesc);

        auto ssaoBlurPSO = std::make_unique<GraphicPSO>(RenderMode::SsaoBlur);
        ssaoBlurPSO->SetPsoDesc(ssaoPSO->GetPsoDescription());
        ssaoBlurPSO->SetRootSignature(*ssaoRootSignature.get());
        ssaoBlurPSO->SetShader(shaders.at(ShaderId::SsaoBlurVS).get());
        ssaoBlurPSO->SetShader(shaders.at(ShaderId::SsaoBlurPS).get());

        auto skyBoxPSO = std::make_unique<GraphicPSO>(RenderMode::SkyBox);
        skyBoxPSO->SetPsoDesc(basePsoDesc);
        skyBoxPSO->SetShader(shaders.at(ShaderId::SkyBoxVS).get());
        skyBoxPSO->SetShader(shaders.at(ShaderId::SkyBoxPS).get());

        depthStencilDesc = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        depthStencilDesc.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        skyBoxPSO->SetDepthStencilState(depthStencilDesc);
        rasterizedDesc = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        rasterizedDesc.CullMode = D3D12_CULL_MODE_NONE;
        skyBoxPSO->SetRasterizationState(rasterizedDesc);

        auto transparentPSO = std::make_unique<GraphicPSO>(RenderMode::Transparent);
        transparentPSO->SetPsoDesc(basePsoDesc);
        D3D12_RENDER_TARGET_BLEND_DESC transparencyBlendDesc = {};
        transparencyBlendDesc.BlendEnable = true;
        transparencyBlendDesc.LogicOpEnable = false;
        transparencyBlendDesc.SrcBlend = D3D12_BLEND_SRC_ALPHA;
        transparencyBlendDesc.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        transparencyBlendDesc.BlendOp = D3D12_BLEND_OP_ADD;
        transparencyBlendDesc.SrcBlendAlpha = D3D12_BLEND_ONE;
        transparencyBlendDesc.DestBlendAlpha = D3D12_BLEND_ZERO;
        transparencyBlendDesc.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        transparencyBlendDesc.LogicOp = D3D12_LOGIC_OP_NOOP;
        transparencyBlendDesc.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        transparentPSO->SetRenderTargetBlendState(0, transparencyBlendDesc);

        const auto snowPass = [&](const GraphicPSO& source, ShaderId ps) {
            auto desc = source.GetPsoDescription();
            desc.InputLayout = {nullptr,0};
            desc.VS = shaders.at(ShaderId::SnowCoverVS)->GetShaderResource();
            desc.PS = shaders.at(ps)->GetShaderResource();
            auto pso = std::make_unique<GraphicPSO>();
            pso->SetPsoDesc(desc);
            pso->Initialize(device_);
            return pso;
        };
        snowCoverPSO = snowPass(*voxelPSO,ShaderId::SnowCoverPS);
        snowNormalsPSO = snowPass(*drawNormalsPso,ShaderId::SnowNormalsPS);

        auto water = voxelDesc;
        water.InputLayout = {nullptr,0};
        water.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        water.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        water.BlendState.RenderTarget[0] = transparencyBlendDesc;
        water.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        water.VS = shaders.at(ShaderId::WaterVS)->GetShaderResource();
        const auto waterPass = [&](ShaderId ps) {
            water.PS = shaders.at(ps)->GetShaderResource();
            auto pipeline = std::make_unique<GraphicPSO>();
            pipeline->SetPsoDesc(water);
            pipeline->Initialize(device_);
            return pipeline;
        };
        waterPSO = waterPass(ShaderId::WaterPS);
        waterGridPSO = waterPass(ShaderId::WaterGridPS);

        auto treeSprite = std::make_unique<GraphicPSO>(RenderMode::AlphaSprites);
        treeSprite->SetPsoDesc(basePsoDesc);
        treeSprite->SetShader(shaders.at(ShaderId::TreeSpriteVS).get());
        treeSprite->SetShader(shaders.at(ShaderId::TreeSpriteGS).get());
        treeSprite->SetShader(shaders.at(ShaderId::TreeSpritePS).get());
        treeSprite->SetInputLayout(
            {treeSpriteInputLayout.data(), static_cast<UINT>(treeSpriteInputLayout.size())});
        treeSprite->SetPrimitiveType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT);
        rasterizedDesc = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        rasterizedDesc.CullMode = D3D12_CULL_MODE_NONE;
        treeSprite->SetRasterizationState(rasterizedDesc);

        auto debugPso = std::make_unique<GraphicPSO>(RenderMode::Debug);
        debugPso->SetPsoDesc(basePsoDesc);
        debugPso->SetShader(shaders.at(ShaderId::QuadVS).get());
        debugPso->SetShader(shaders.at(ShaderId::QuadPS).get());

        auto quadPso = std::make_unique<GraphicPSO>(RenderMode::Quad);
        quadPso->SetPsoDesc(basePsoDesc);
        quadPso->SetShader(shaders.at(ShaderId::QuadVS).get());
        quadPso->SetShader(shaders.at(ShaderId::QuadPS).get());
        quadPso->SetSampleCount(1);
        quadPso->SetSampleQuality(0);
        quadPso->SetDSVFormat(DXGI_FORMAT_UNKNOWN);
        depthStencilDesc = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
        depthStencilDesc.DepthEnable = false;
        depthStencilDesc.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        quadPso->SetDepthStencilState(depthStencilDesc);

        psos[opaquePSO->GetRenderMode()] = std::move(opaquePSO);
        psos[transparentPSO->GetRenderMode()] = std::move(transparentPSO);
        psos[alphaDropPso->GetRenderMode()] = std::move(alphaDropPso);
        psos[skyBoxPSO->GetRenderMode()] = std::move(skyBoxPSO);
        psos[treeSprite->GetRenderMode()] = std::move(treeSprite);
        psos[shadowMapPSO->GetRenderMode()] = std::move(shadowMapPSO);
        psos[shadowMapDropPSO->GetRenderMode()] = std::move(shadowMapDropPSO);
        psos[drawNormalsPso->GetRenderMode()] = std::move(drawNormalsPso);
        psos[drawNormalsDropPso->GetRenderMode()] = std::move(drawNormalsDropPso);
        psos[ssaoPSO->GetRenderMode()] = std::move(ssaoPSO);
        psos[ssaoBlurPSO->GetRenderMode()] = std::move(ssaoBlurPSO);
        psos[debugPso->GetRenderMode()] = std::move(debugPso);
        psos[quadPso->GetRenderMode()] = std::move(quadPso);

        for (auto &pso: psos) {
            pso.second->Initialize(device_);
        }
    }
}
