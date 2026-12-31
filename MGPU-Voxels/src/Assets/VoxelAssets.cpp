//
// Created by SyperOlao on 15.12.2026.
//

#include "VoxelAssets.h"
#include "../../FrameResource.h"
#include "Voxels/VoxelModelBuilder.h"
#include "Voxels/MeshScheduler.h"
#include "GDevice.h"
#include "Material.h"
#include "Voxels/VoxelChunk.h"
#include <DirectXTex.h>
#include "BlockTiles.h"
#include <cstring>
#include <algorithm>
#include <stdexcept>

namespace Common {
    VoxelAssets::VoxelAssets(const std::shared_ptr<GDevice>& device)
        : device_(device), gpuMesher_(device->GetDXDevice().Get()), loader(device) {}

    void VoxelAssets::LoadStartupTextures() {
        auto queue = device_->GetCommandQueue(GQueueType::Compute);
        auto cmd = queue->GetCommandList();
        LoadStudyTexture(cmd);
        queue->WaitForFenceValue(queue->ExecuteCommandList(cmd));
        GenerateMipMaps();
        // The extra SRV is a Texture2DArray, outside the ordinary Texture2D table.
        srvHeap = device_->AllocateDescriptors(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, TextureCount() + 1);
        BuildMaterials();
        const auto skyIndex = SkyIndex();
        const auto texture = loader.GetTexture(skyIndex);
        const auto desc = texture->GetD3D12Resource()->GetDesc();
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Format = GetSRGBFormat(desc.Format);
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        view.TextureCube.MipLevels = desc.MipLevels;
        texture->CreateShaderResourceView(&view, &srvHeap, skyIndex);
    }

    void VoxelAssets::LoadStudyTexture(const std::shared_ptr<GCommandList>& cmdList) {
        const auto load = [&](BuiltinTexture id, const wchar_t* name, const wchar_t* path,
                              TextureUsage usage = TextureUsage::Diffuse) {
            auto texture = GTexture::LoadTextureFromFile(path, cmdList, usage);
            texture->SetName(name);
            loader.AddTexture(texture);
            textureIndices_[id] = loader.GetTextureIndex(name);
        };
        load(BuiltinTexture::Sky, L"skyTex", L"Data\\Textures\\skymap.dds");
        load(BuiltinTexture::Seamless, L"seamless", L"Data\\Textures\\seamless_grass.jpg");
        load(BuiltinTexture::DefaultNormal, L"defaultNormalMap", L"Data\\Textures\\default_nmap.dds",
             TextureUsage::Normalmap);
    }
    void VoxelAssets::GenerateMipMaps() {
        std::vector<GTexture*> generatedMipTextures;

        auto textures = loader.GetTextures();

        for (auto&& texture : textures) {
            texture->ClearTrack();

            if ((texture->GetD3D12Resource()->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0)
                continue;

            if (!texture->HasMipMap) {
                generatedMipTextures.push_back(texture.get());
            }
        }

        if (generatedMipTextures.empty())
            return;
        auto graphicQueue = device_->GetCommandQueue(GQueueType::Graphics);
        auto graphicList = graphicQueue->GetCommandList();

        for (auto&& texture : generatedMipTextures) {
            graphicList->TransitionBarrier(texture->GetD3D12Resource(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        graphicQueue->WaitForFenceValue(graphicQueue->ExecuteCommandList(graphicList));

        const auto computeQueue = device_->GetCommandQueue(GQueueType::Compute);
        auto computeList = computeQueue->GetCommandList();
        GTexture::GenerateMipMaps(computeList, generatedMipTextures.data(), generatedMipTextures.size());
        computeQueue->WaitForFenceValue(computeQueue->ExecuteCommandList(computeList));

        graphicList = graphicQueue->GetCommandList();
        for (auto&& texture : generatedMipTextures) {
            graphicList->TransitionBarrier(texture->GetD3D12Resource(),
                                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
        graphicQueue->WaitForFenceValue(graphicQueue->ExecuteCommandList(graphicList));

        for (auto&& pair : textures) {
            pair->ClearTrack();
        }
    }
    void VoxelAssets::BuildMaterials() {
        auto seamless = std::make_shared<Material>(L"seamless", RenderMode::Opaque);
        seamless->FresnelR0 = Vector3(0.02f, 0.02f, 0.02f);
        seamless->Roughness = 0.1f;

        const auto diffuse = textureIndices_.at(BuiltinTexture::Seamless);
        const auto normal = textureIndices_.at(BuiltinTexture::DefaultNormal);
        seamless->SetDiffuseTexture(loader.GetTexture(diffuse), diffuse);
        seamless->SetNormalMap(loader.GetTexture(normal), normal);
        loader.AddMaterial(seamless);
        materialIndices_[BuiltinMaterial::Seamless] = seamless->GetIndex();

        auto skyBox = std::make_shared<Material>(L"sky", RenderMode::SkyBox);
        skyBox->DiffuseAlbedo = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        skyBox->FresnelR0 = Vector3(0.1f, 0.1f, 0.1f);
        skyBox->Roughness = 1.0f;
        skyBox->SetNormalMap(loader.GetTexture(normal), normal);
        const auto sky = SkyIndex();
        skyBox->SetDiffuseTexture(loader.GetTexture(sky), sky);
        loader.AddMaterial(skyBox);
        materialIndices_[BuiltinMaterial::Sky] = skyBox->GetIndex();

        seamless->InitMaterial(&srvHeap);
    }

    void VoxelAssets::BuildBlockTextures(const std::shared_ptr<GCommandList>& cmd, bool stage6) {
        const auto tiles = Voxels::BuildTiles(stage6);
        constexpr UINT16 layers = Voxels::TileCount;
        constexpr UINT side = Voxels::TileSide;
        // Use the same color conversion as the scene target. The shared engine
        // can disable sRGB views, in which case decoding only the tiles darkens them.
        const auto format = GetSRGBFormat(DXGI_FORMAT_R8G8B8A8_UNORM);
        DirectX::ScratchImage base, mips;
        ThrowIfFailed(base.Initialize2D(format, side, side, layers, 1));
        for (unsigned layer = 0; layer < layers; ++layer) {
            const auto* image = base.GetImage(0, layer, 0);
            for (UINT y = 0; y < side; ++y)
                std::memcpy(image->pixels + y * image->rowPitch, tiles[layer].data() + y * side, side * 4);
        }

        ThrowIfFailed(DirectX::GenerateMipMaps(base.GetImages(), base.GetImageCount(), base.GetMetadata(),
                                               DirectX::TEX_FILTER_BOX, 0, mips));
        const auto levels = static_cast<UINT16>(mips.GetMetadata().mipLevels);
        // Keep only the menu-sized mip on the CPU. Opening B never reads the atlases again.
        constexpr auto icon = Voxels::IconSide;
        unsigned iconMip = 0;
        while ((side >> iconMip) > icon) ++iconMip;
        for (unsigned layer = 0; layer < layers; ++layer) {
            const auto* image = mips.GetImage(iconMip, layer, 0);
            for (unsigned y = 0; y < icon; ++y)
                std::memcpy(blockIcons_[layer].data() + y*icon, image->pixels + y*image->rowPitch, icon*4);
        }
        const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(format, side, side, layers, levels);
        blockTextures_ = std::make_shared<GTexture>(device_, desc, L"Voxel materials");
        std::vector<D3D12_SUBRESOURCE_DATA> data;
        ThrowIfFailed(DirectX::PrepareUpload(device_->GetDXDevice().Get(), mips.GetImages(),
                                             mips.GetImageCount(), mips.GetMetadata(), data));
        cmd->UpdateSubresource(*blockTextures_, data.data(), data.size());
        cmd->TransitionBarrier(blockTextures_->GetD3D12Resource(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->FlushResourceBarriers();

        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = format;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Texture2DArray.ArraySize = layers;
        view.Texture2DArray.MipLevels = levels;
        blockTextures_->CreateShaderResourceView(&view, &srvHeap, BlockTextureIndex());
    }

    void VoxelAssets::RecordStartupModels(const std::shared_ptr<GCommandList>& cmd, bool stage6) {
        BuildBlockTextures(cmd, stage6);
        const auto sphere = CreateMeshSlot();
        builtinMeshes_.emplace(BuiltinMesh::Sphere, sphere);
        slots_.at(sphere).current.model = loader.GenerateSphere(cmd);
        const auto quad = CreateMeshSlot();
        builtinMeshes_.emplace(BuiltinMesh::Quad, quad);
        slots_.at(quad).current.model = loader.GenerateQuad(cmd);
    }

    void VoxelAssets::FinishStartup() {
        loader.ClearTrackedObjects();
    }

    UINT VoxelAssets::TextureCount() const {
        return static_cast<UINT>(loader.GetLoadTexturesCount());
    }

    UINT VoxelAssets::MaterialCapacity() {
        UINT count = 1;
        for (auto& material : loader.GetMaterials())
            count = std::max(count, material->GetIndex() + 1);
        return count;
    }

    UINT VoxelAssets::MaterialIndex(BuiltinMaterial material) const {
        return materialIndices_.at(material);
    }

    void VoxelAssets::CopyMaterialConstants(const FrameResource& frame) {
        for (auto& material : loader.GetMaterials()) {
            material->Update();
            frame.materialBuffer->CopyData(material->GetIndex(), material->GetMaterialConstantData());
        }
    }
    GDescriptor* VoxelAssets::Textures() {
        return &srvHeap;
    }
    UINT VoxelAssets::SkyIndex() const {
        return textureIndices_.at(BuiltinTexture::Sky);
    }

    MeshId VoxelAssets::FindMesh(BuiltinMesh mesh) const {
        return builtinMeshes_.at(mesh);
    }

    VoxelAssets::ModelVersion VoxelAssets::ResolveMesh(const MeshId id) const {
        auto it = slots_.find(id);
        return it == slots_.end() ? ModelVersion{} : it->second.current;
    }

    void VoxelAssets::ObserveMainDraw(MeshId id) {
        auto& stamp = slots_.at(id).current.dirtySince;
        if (metrics_) metrics_->firstDraws.Observe(stamp);
        else stamp = {};
    }

    MeshId VoxelAssets::CreateMeshSlot() {
        const auto id = nextId_++;
        slots_.try_emplace(id);
        return id;
    }

    void VoxelAssets::RemoveMesh(MeshId id) {
        pending_.erase(id);
        slots_.erase(id);
        for (auto it = builtinMeshes_.begin(); it != builtinMeshes_.end();) {
            if (it->second == id)
                it = builtinMeshes_.erase(it);
            else
                ++it;
        }
    }

    void VoxelAssets::QueueMesh(MeshId id, GeometryGenerator::MeshData data, const MeshLayout layout,
                                std::function<bool()> current, Profiling::TimePoint dirtySince) {
        Queue(id, {std::move(data), layout, {}, false, dirtySince}, std::move(current));
    }

    void VoxelAssets::QueueGpuMesh(MeshId id, const Voxels::ChunkNeighbors& chunk, bool merge,
                                  std::function<bool()> current, Profiling::TimePoint dirtySince,
                                  std::shared_ptr<const Voxels::GpuBlocks> generated, Voxels::ChunkLod lod) {
        Queue(id, {{}, MeshLayout::VoxelQuads,
                   std::make_unique<Voxels::GpuMeshInput>(chunk,std::move(generated),lod), merge, dirtySince},
              std::move(current));
    }

    void VoxelAssets::Queue(MeshId id, Request request, std::function<bool()> current) {
        auto& slot = slots_.at(id);
        pending_.insert_or_assign(id, std::move(request));
        slot.ready = false;
        slot.stillCurrent = std::move(current);
        ++slot.revision;
    }

    VoxelAssets::Batch VoxelAssets::RecordUploads(const std::shared_ptr<GCommandList>& cmd) {
        Batch batch;
        batch.reserve(pending_.size());
        auto* stats = metrics_ ? &metrics_->uploads : nullptr;
        if (stats) stats->pending = static_cast<unsigned>(pending_.size());
        for (auto& [id, request] : pending_) {
            Upload upload{id, slots_.at(id).revision};
            upload.version.layout = request.layout;
            if (request.gpu) {
                upload.bytes = request.gpu->UploadBytes();
                using Clock = std::chrono::steady_clock;
                const auto start = stats ? Clock::now() : Clock::time_point{};
                // GCommandQueue returns 1 as a fallback if the frequency query failed.
                const auto frequency = stats ? device_->GetCommandQueue()->GetTimestampFreq() : 0;
                upload.build = gpuMesher_.Record(cmd->GetGraphicsCommandList().Get(), *request.gpu, request.merge,
                    Voxels::GpuMesher::MaxQuads, frequency > 1 ? frequency : 0);
                if (stats) {
                    stats->inputBytes += upload.bytes;
                    stats->dispatchMs += Profiling::ElapsedMs(start, Clock::now());
                }
            } else {
                if (request.layout == MeshLayout::VoxelQuads)
                    upload.version.ranges = std::make_shared<Voxels::SurfaceRanges>(
                        Voxels::SurfaceRanges::Partition(request.data));
                const auto vertices = request.data.Vertices.size() * sizeof(Vertex);
                const auto indices = request.data.Indices32.size() * sizeof(DWORD);
                upload.bytes = indices ? vertices + indices : 0;
                if (stats) {
                    stats->vertexBytes += indices ? vertices : 0;
                    stats->indexBytes += indices;
                }
                const auto cost=MeshCost(request.data);
                upload.version.model = Voxels::VoxelModelBuilder::Upload(std::move(request.data), cmd, stats);
                if (upload.version.model) {
                    models_.push_back({upload.version.model,cost});
                    modelBytes_=modelBytes_+cost;
                }
            }
            upload.version.dirtySince = request.dirtySince;
            batch.push_back(std::move(upload));
        }
        pending_.clear();
        return batch;
    }

    void VoxelAssets::MarkSubmitted(Batch batch, UINT64 fence) {
        if (!batch.empty())
            inFlight_.push_back({std::move(batch), fence,
                                 metrics_ ? std::chrono::steady_clock::now() : Profiling::TimePoint{}});
        if (metrics_) {
            auto& u = metrics_->uploads;
            for (const auto& submission : inFlight_) {
                u.inFlight += static_cast<unsigned>(submission.batch.size());
                for (const auto& upload : submission.batch) u.inFlightBytes += upload.bytes;
            }
        }
    }

    Voxels::StreamMemory VoxelAssets::MeshCost(const GeometryGenerator::MeshData& data) {
        if (data.Indices32.empty()) return {};
        using Budget=Voxels::StreamBudget;
        const auto vb=data.Vertices.size()*sizeof(Vertex), ib=data.Indices32.size()*sizeof(DWORD);
        // NativeMesh owns the vectors, GBuffer keeps a CPU blob for each D3D buffer.
        return {vb+ib+data.Vertices.capacity()*sizeof(Vertex)+data.Indices32.capacity()*sizeof(DWORD),
                Budget::Aligned(vb)+Budget::Aligned(ib)};
    }

    Voxels::StreamMemory VoxelAssets::MeshUsage() const {
        using Budget=Voxels::StreamBudget;
        auto used=modelBytes_;
        used.vram+=gpuMesher_.PoolSize()*Budget::Page;
        for (const auto& [id,request] : pending_)
            used=used+(request.gpu ? Voxels::StreamMemory{0,Budget::Page} : MeshCost(request.data));
        return used;
    }

    void VoxelAssets::ReclaimMeshes(std::size_t reserve) {
        models_.erase(std::remove_if(models_.begin(),models_.end(),[&](const Allocation& item) {
            if (!item.model.expired()) return false;
            modelBytes_.ram-=item.cost.ram;
            modelBytes_.vram-=item.cost.vram;
            return true;
        }),models_.end());
        gpuMesher_.TrimPool(reserve);
    }

    bool VoxelAssets::UploadsFull() const {
        if (!pending_.empty()) return true;
        std::size_t count = 0, bytes = 0;
        for (const auto& submission : inFlight_) {
            count += submission.batch.size();
            for (const auto& upload : submission.batch) bytes += upload.bytes;
        }
        return Voxels::UploadBudget::Full(count,bytes);
    }

    void VoxelAssets::PublishCompletedUploads(const GCommandQueue& queue) {
        using Clock = std::chrono::steady_clock;
        auto* stats = metrics_ ? &metrics_->uploads : nullptr;
        const auto start = stats ? Clock::now() : Clock::time_point{};
        while (!inFlight_.empty() && queue.IsFinish(inFlight_.front().fence)) {
            for (auto& upload : inFlight_.front().batch) {
                auto slot = slots_.find(upload.id);
                // The world may have changed again while this upload was waiting on its fence.
                if (slot == slots_.end() || slot->second.revision != upload.revision ||
                    (slot->second.stillCurrent && !slot->second.stillCurrent())) {
                    if (stats) ++stats->discarded;
                    continue;
                }
                if (upload.build) {
                    auto ranges = std::make_shared<Voxels::SurfaceRanges>();
                    const auto header = upload.build->ReadHeader(ranges->water, stats ? &stats->gpuMeshMs : nullptr);
                    if (header.overflow)
                        throw DxException(L"GPU voxel mesh exceeded its quad capacity");
                    ranges->leaves = header.draw[1].InstanceCount;
                    ranges->opaque = header.draw[2].InstanceCount;
                    if (ranges->leaves || ranges->opaque)
                        upload.version.indirect = std::move(upload.build->mesh);
                    upload.version.ranges = std::move(ranges);
                }
                // Publishing an empty version also removes the previous surface.
                slot->second.current = std::move(upload.version);
                slot->second.ready = true;
                if (stats) {
                    ++stats->published;
                    const auto submitted = inFlight_.front().submitted;
                    if (submitted != Profiling::TimePoint{})
                        stats->submitToPublish.Add(Profiling::ElapsedMs(submitted, Clock::now()));
                }
            }
            inFlight_.pop_front();
        }
        if (stats) stats->publishMs += Profiling::ElapsedMs(start, Clock::now());
    }
}
