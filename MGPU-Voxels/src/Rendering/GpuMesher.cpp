#include "GpuMesher.h"
#include "Profiling/FrameMetrics.h"
#include "GpuGenerator.h"
#include "d3dUtil.h"
#include <d3dcompiler.h>
#include <cstddef>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

namespace Voxels {
    using namespace PEPEngine::Utils;
    static_assert(VoxelChunk::Size == 16 && GpuMeshInput::MaxBytes == sizeof(MeshHeader) + 18*18*18);
    static_assert(GpuMesher::HeaderOffset + GpuMeshInput::MaxBytes <= D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);

    GpuMeshInput::GpuMeshInput(const ChunkNeighbors& chunk, std::shared_ptr<const GpuBlocks> source, ChunkLod detail)
        : generated(std::move(source)), lod(detail) {
        constexpr int n = VoxelChunk::Size;
        if (generated) {
            // Snapshot only the six current faces. They can come from CPU
            // edits, a streaming border, another generator or an absent chunk.
            for (int i=0; i<n; ++i) for (int j=0; j<n; ++j) {
                const int k=i*n+j;
                blocks[k]         = chunk.GetBlock(-1,i,j);
                blocks[k+n*n]     = chunk.GetBlock(n,i,j);
                blocks[k+2*n*n]   = chunk.GetBlock(i,-1,j);
                blocks[k+3*n*n]   = chunk.GetBlock(i,n,j);
                blocks[k+4*n*n]   = chunk.GetBlock(i,j,-1);
                blocks[k+5*n*n]   = chunk.GetBlock(i,j,n);
            }
            return;
        }
        for (int x = -1; x <= n; ++x)
            for (int y = -1; y <= n; ++y)
                for (int z = -1; z <= n; ++z) {
                    // Only the six axis neighbors are used. Leave edges and corners empty.
                    if ((x < 0 || x == n) + (y < 0 || y == n) + (z < 0 || z == n) > 1) continue;
                    blocks[((x+1)*Side + y+1)*Side + z+1] = chunk.GetBlock(x,y,z);
                }
    }

    namespace {
        // One DWORD per global ID. Pad the array for HLSL uint4 indexing.
        constexpr UINT TimingOffset = sizeof(MeshHeader)+GpuMesher::HeaderOffset;
        constexpr UINT TableWords = (BlockCount + 3u) & ~3u;
        constexpr UINT SettingWords = 8 + TableWords;
        static_assert(SettingWords + 8 <= D3D12_MAX_ROOT_COST); // Two root UAVs and two SRVs.
        static_assert(MaterialCount * 16 * sizeof(UINT) <= 32 * 1024);
        static_assert(MaterialCount <= 256 && TileCount <= 256);
        constexpr auto BlockTable = [] {
            std::array<UINT, TableWords> data{};
            for (const auto& b : Blocks) {
                data[static_cast<unsigned>(b.id)] =
                    static_cast<UINT>(b.side) | (static_cast<UINT>(b.top) << 8) |
                    (static_cast<UINT>(b.bottom) << 16) | (static_cast<UINT>(b.surface) << 24);
            }
            return data;
        }();

        // All owners are on the render thread. A pool-only reference means
        // neither the submission FIFO nor any live slot or frame needs it.
        template<class T, class Factory>
        std::shared_ptr<const T> Acquire(std::vector<std::shared_ptr<const T>>& pool, Factory create) {
            for (const auto& item : pool)
                if (item.use_count() == 1) return item;
            return pool.emplace_back(std::make_shared<T>(create()));
        }

        ComPtr<ID3D12Resource> Buffer(ID3D12Device* device, D3D12_HEAP_TYPE type, UINT bytes,
                                     D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
            const CD3DX12_HEAP_PROPERTIES heap(type);
            const auto desc = CD3DX12_RESOURCE_DESC::Buffer(bytes, flags);
            ComPtr<ID3D12Resource> buffer;
            ThrowIfFailed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                                          IID_PPV_ARGS(&buffer)));
            return buffer;
        }
    }

    GpuMesher::GpuMesher(ID3D12Device* device) : device_(device) {
        CD3DX12_ROOT_PARAMETER params[5];
        params[0].InitAsUnorderedAccessView(0);
        params[1].InitAsConstants(SettingWords, 0);
        params[2].InitAsUnorderedAccessView(1);
        params[3].InitAsShaderResourceView(0);
        params[4].InitAsShaderResourceView(1);
        const CD3DX12_ROOT_SIGNATURE_DESC desc(5, params);
        ComPtr<ID3DBlob> blob;
        ThrowIfFailed(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr));
        ThrowIfFailed(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                  IID_PPV_ARGS(&root_)));
        const auto count = std::to_string(MaterialCount);
        const D3D_SHADER_MACRO defines[] = {{"VOXEL_MATERIALS", count.c_str()}, {nullptr, nullptr}};
        const auto pipeline = [&](const char* entry, ComPtr<ID3D12PipelineState>& pso) {
            ComPtr<ID3DBlob> code, error;
            const auto hr = D3DCompileFromFile(L"Shaders\\VoxelMeshing.hlsl", defines,
                D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, "cs_5_1", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &error);
            if (error) OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
            ThrowIfFailed(hr);
            D3D12_COMPUTE_PIPELINE_STATE_DESC state{};
            state.pRootSignature = root_.Get();
            state.CS = {code->GetBufferPointer(), code->GetBufferSize()};
            ThrowIfFailed(device->CreateComputePipelineState(&state, IID_PPV_ARGS(&pso)));
        };
        pipeline("ReduceLod", reduce_);
        pipeline("PackHalo", halo_);
        pipeline("Build", build_);
        pipeline("Finish", finish_);

        // One count and at most one quad per cell in each (face, slice, material)
        // partition. ReduceLod uses its first 512 words before Build starts.
        constexpr UINT side = VoxelChunk::Size;
        constexpr UINT partitions = 6 * side * MaterialCount;
        mergeScratch_ = Buffer(device, D3D12_HEAP_TYPE_DEFAULT, partitions * (1 + side*side) * sizeof(UINT),
                               D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);

        D3D12_INDIRECT_ARGUMENT_DESC arg{};
        arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
        const D3D12_COMMAND_SIGNATURE_DESC draw{sizeof(D3D12_DRAW_ARGUMENTS), 1, &arg, 0};
        ThrowIfFailed(device->CreateCommandSignature(&draw, nullptr, IID_PPV_ARGS(&signature_)));
    }

    void GpuMesher::TrimPool(std::size_t reserve) {
        // The last frame and submission must both retire before reuse. Spread
        // routine driver releases over several collections after a large shrink.
        std::size_t spare=0, released=0;
        meshes_.erase(std::remove_if(meshes_.begin(),meshes_.end(),[&](const auto& item) {
            if (item.use_count()!=1 || ++spare<=reserve) return false;
            return !reserve || ++released<=4;
        }),meshes_.end());
    }

    GpuBuild GpuMesher::Record(ID3D12GraphicsCommandList* cmd, const GpuMeshInput& input,
                               bool merge, UINT capacity, UINT64 frequency) {
        if (capacity > MaxQuads) throw std::invalid_argument("Invalid GPU quad capacity");
        GpuBuild job;
        job.generated=input.generated;
        if (frequency && !stamps_) {
            const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,2,0};
            if (FAILED(device_->CreateQueryHeap(&desc,IID_PPV_ARGS(&stamps_)))) frequency=0;
        }
        job.frequency=frequency;
        job.mesh = Acquire(meshes_, [&] {
            return IndirectMesh{Buffer(device_.Get(), D3D12_HEAP_TYPE_DEFAULT, HeaderOffset + GpuMeshInput::MaxBytes,
                D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), signature_};
        });
        job.transfer = Acquire(transfers_, [&] {
            return MeshTransfer{
                Buffer(device_.Get(), D3D12_HEAP_TYPE_UPLOAD, GpuMeshInput::MaxBytes, D3D12_RESOURCE_STATE_GENERIC_READ),
                Buffer(device_.Get(), D3D12_HEAP_TYPE_READBACK, TimingOffset + 2*sizeof(UINT64),
                       D3D12_RESOURCE_STATE_COPY_DEST)};
        });

        void* data = nullptr;
        const D3D12_RANGE noRead{0,0};
        auto* upload = job.transfer->upload.Get();
        ThrowIfFailed(upload->Map(0, &noRead, &data));
        std::memcpy(data, &input.reset, sizeof(MeshHeader));
        std::memcpy(static_cast<char*>(data)+sizeof(MeshHeader),input.blocks.data(),
                    input.UploadBytes()-sizeof(MeshHeader));
        upload->Unmap(0, nullptr);

        // These private buffers never enter the engine state tracker. All stages
        // run on the same direct list, before the first graphics PSO is bound.
        auto* output = job.mesh->buffer.Get();
        // New and retired buffers start in COMMON. The copy promotes to COPY_DEST.
        cmd->CopyBufferRegion(output, HeaderOffset, upload, 0,
                              job.generated ? sizeof(MeshHeader) : input.UploadBytes());
        auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(output, D3D12_RESOURCE_STATE_COPY_DEST,
                                                           D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmd->ResourceBarrier(1, &barrier);
        cmd->SetComputeRootSignature(root_.Get());
        cmd->SetComputeRootUnorderedAccessView(0, output->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(2, mergeScratch_->GetGPUVirtualAddress());
        const UINT level=job.generated ? UINT(input.lod.level) : 0;
        const UINT settings[]{HeaderOffset, capacity, merge ? 1u : 0u, level};
        cmd->SetComputeRoot32BitConstants(1, 4, settings, 0);
        cmd->SetComputeRoot32BitConstants(1, TableWords, BlockTable.data(), 4);
        if (frequency) cmd->EndQuery(stamps_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        if (const auto& source=job.generated) {
            cmd->SetComputeRootShaderResourceView(3,source->buffer->GetGPUVirtualAddress()+source->offset);
            cmd->SetComputeRootShaderResourceView(4,upload->GetGPUVirtualAddress()+sizeof(MeshHeader));
            const auto& lod=input.lod;
            const UINT detail[]{UINT(lod.firstY),UINT(lod.endY),UINT(lod.detailed),UINT(lod.detailed>>32)};
            cmd->SetComputeRoot32BitConstants(1,4,detail,4+TableWords);
            if (level) {
                cmd->SetPipelineState(reduce_.Get());
                const UINT groups=4u>>level;
                cmd->Dispatch(groups,groups,groups);
                barrier=CD3DX12_RESOURCE_BARRIER::UAV(mergeScratch_.Get());
                cmd->ResourceBarrier(1,&barrier);
            }
            cmd->SetPipelineState(halo_.Get());
            cmd->Dispatch((UINT(input.blocks.size())+255)/256,1,1);
            barrier=CD3DX12_RESOURCE_BARRIER::UAV(level ? nullptr : output);
            cmd->ResourceBarrier(1,&barrier);
        }
        cmd->SetPipelineState(build_.Get());
        cmd->Dispatch(VoxelChunk::Size, 6, 1);

        barrier = CD3DX12_RESOURCE_BARRIER::UAV(mergeScratch_.Get());
        cmd->ResourceBarrier(1, &barrier);
        cmd->SetPipelineState(finish_.Get());
        cmd->Dispatch(1, 1, 1);
        // The next chunk may reuse scratch as soon as Finish has read it.
        cmd->ResourceBarrier(1, &barrier);

        barrier = CD3DX12_RESOURCE_BARRIER::Transition(output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT |
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        cmd->ResourceBarrier(1, &barrier);
        if (frequency) {
            cmd->EndQuery(stamps_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
            cmd->ResolveQueryData(stamps_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,
                                  job.transfer->readback.Get(),TimingOffset);
        }
        cmd->CopyBufferRegion(job.transfer->readback.Get(), 0, output, HeaderOffset, sizeof(MeshHeader));
        // A cell can contribute at most six faces, even without greedy merging.
        // Schedule the copy now, never stall the queue to retrieve a size.
        const auto water = job.generated ? job.generated->water :
            std::count(input.blocks.begin(), input.blocks.end(), BlockType::Water);
        job.waterLimit = std::min(capacity, static_cast<UINT>(water) * 6u);
        if (job.waterLimit)
            cmd->CopyBufferRegion(job.transfer->readback.Get(), sizeof(MeshHeader), output, 0,
                                  job.waterLimit * sizeof(UINT));
        return job;
    }

    MeshHeader GpuBuild::ReadHeader(std::vector<UINT>& water, double* meshMs) const {
        void* data = nullptr;
        const bool timed=frequency && meshMs;
        const D3D12_RANGE header{0,timed ? TimingOffset+2*sizeof(UINT64) : sizeof(MeshHeader)}, noWrite{0,0};
        auto* readback = transfer->readback.Get();
        ThrowIfFailed(readback->Map(0, &header, &data));
        MeshHeader result;
        std::memcpy(&result, data, sizeof(result));
        if (timed) {
            UINT64 ticks[2];
            std::memcpy(ticks,static_cast<char*>(data)+TimingOffset,sizeof(ticks));
            *meshMs+=Profiling::GpuElapsedMs(ticks[0],ticks[1],frequency);
        } else if (meshMs) {
            // The job may have been submitted before F10/F11 enabled queries.
            *meshMs = std::numeric_limits<double>::quiet_NaN();
        }
        const UINT count = result.draw[0].InstanceCount;
        readback->Unmap(0, &noWrite);
        const UINT64 total = UINT64(count) + result.draw[1].InstanceCount + result.draw[2].InstanceCount;
        if (count > waterLimit || total > GpuMesher::MaxQuads || total != (result.overflow ? 0 : result.attempted))
            throw std::runtime_error("Invalid GPU surface ranges");
        water.resize(count);
        if (count) {
            const D3D12_RANGE range{sizeof(result),sizeof(result) + count*sizeof(UINT)};
            ThrowIfFailed(readback->Map(0, &range, &data));
            std::memcpy(water.data(), static_cast<char*>(data) + sizeof(result), count * sizeof(UINT));
            readback->Unmap(0, &noWrite);
        }
        return result;
    }

    void IndirectMesh::Draw(ID3D12GraphicsCommandList* cmd, UINT slot, Surface surface, UINT firstQuad) const {
        // SV_InstanceID is local to the draw. Offset the byte-address view itself.
        cmd->SetGraphicsRootShaderResourceView(slot, buffer->GetGPUVirtualAddress() + firstQuad * sizeof(UINT));
        const auto offset = (static_cast<UINT>(surface)-1) * sizeof(D3D12_DRAW_ARGUMENTS);
        cmd->ExecuteIndirect(signature.Get(), 1, buffer.Get(), GpuMesher::HeaderOffset + offset, nullptr, 0);
    }
}
