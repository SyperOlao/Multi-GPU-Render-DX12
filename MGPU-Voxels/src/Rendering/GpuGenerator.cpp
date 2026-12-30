#include "GpuGenerator.h"
#include "Profiling/FrameMetrics.h"
#include "d3dUtil.h"
#include <d3dcompiler.h>
#include <cstring>
#include <stdexcept>

namespace Voxels {
    using Microsoft::WRL::ComPtr;
    using namespace PEPEngine::Utils;

    namespace {
        constexpr UINT Count = VoxelChunk::Volume;
        constexpr UINT QueryCount = 4;
        constexpr UINT Timestamps = 2*Count;
        struct Input {
            int columns[256][4];
            int sites[32][4];
            unsigned char edits[Count];
        };
        static_assert(Count == 4096 && offsetof(Input,edits) == 4608 && BlockCount < 256);
        static_assert(unsigned(BlockType::Air)==0 && unsigned(BlockType::Stone)==3 &&
                      unsigned(BlockType::Wood)==6 && unsigned(BlockType::Leaves)==7 &&
                      unsigned(BlockType::Ore)==8 && unsigned(BlockType::Water)==9);

        struct Constants {
            Cell origin;
            unsigned seed;
            int version, bottom, sea, amplitude, noiseStep, tunnelWidth;
            unsigned plants, hasEdits;
            Cell firstRegion;
        };
        static_assert(sizeof(Constants)==15*sizeof(UINT));

        int FirstRegion(int p) {
            const auto v = std::int64_t(p)-6;
            return static_cast<int>(v/12 - (v%12 < 0));
        }

        // Private buffers decay to COMMON between ExecuteCommandLists calls.
        ComPtr<ID3D12Resource> Buffer(ID3D12Device* device, D3D12_HEAP_TYPE type, UINT bytes) {
            const CD3DX12_HEAP_PROPERTIES heap(type);
            const auto desc = CD3DX12_RESOURCE_DESC::Buffer(bytes, type==D3D12_HEAP_TYPE_DEFAULT ?
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
            const auto state = type==D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ :
                type==D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON;
            ComPtr<ID3D12Resource> result;
            ThrowIfFailed(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,
                IID_PPV_ARGS(&result)));
            return result;
        }
    }

    struct GpuGenerator::Impl {
        using Result = GenerationQueue::Result;
        struct Slot {
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> cmd;
            ComPtr<ID3D12Resource> upload, readback;
            std::shared_ptr<GpuBlocks> output;
            Result result{};
        };
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12Fence> fence;
        ComPtr<ID3D12RootSignature> root;
        ComPtr<ID3D12PipelineState> generate, veins, apply;
        ComPtr<ID3D12Resource> scratch;
        ComPtr<ID3D12QueryHeap> queries;
        UINT64 frequency = 0, submitted = 0, collected = 0;
        unsigned recorded = 0;
        std::array<Slot,GenerationQueue::MaxJobs> slots;
        // Only the owner thread submits work and retires slices.
        using FreeList = std::vector<std::unique_ptr<GpuBlocks>>;
        std::shared_ptr<FreeList> free = std::make_shared<FreeList>();

        explicit Impl(ID3D12CommandQueue* graphics) : queue(graphics) {
            if (!queue || queue->GetDesc().Type!=D3D12_COMMAND_LIST_TYPE_DIRECT)
                throw std::invalid_argument("Generation requires the renderer's direct queue");
            free->reserve(SpareSlices);
            ThrowIfFailed(queue->GetDevice(IID_PPV_ARGS(&device)));
            ThrowIfFailed(queue->GetTimestampFrequency(&frequency));
            ThrowIfFailed(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
            const D3D12_QUERY_HEAP_DESC query{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,QueryCount,0};
            ThrowIfFailed(device->CreateQueryHeap(&query,IID_PPV_ARGS(&queries)));
            CD3DX12_ROOT_PARAMETER params[4];
            params[0].InitAsConstants(15,0);
            params[1].InitAsShaderResourceView(0);
            params[2].InitAsUnorderedAccessView(0);
            params[3].InitAsUnorderedAccessView(1);
            const CD3DX12_ROOT_SIGNATURE_DESC desc(4,params);
            ComPtr<ID3DBlob> blob;
            ThrowIfFailed(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr));
            ThrowIfFailed(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),
                IID_PPV_ARGS(&root)));
            const auto compile = [&](const char* entry, ComPtr<ID3D12PipelineState>& pso) {
                ComPtr<ID3DBlob> code, error;
                const auto hr = D3DCompileFromFile(L"Shaders\\VoxelGeneration.hlsl",nullptr,nullptr,entry,
                    "cs_5_1",D3DCOMPILE_ENABLE_STRICTNESS,0,&code,&error);
                if (FAILED(hr) && error) OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
                ThrowIfFailed(hr);
                D3D12_COMPUTE_PIPELINE_STATE_DESC state{};
                state.pRootSignature=root.Get();
                state.CS={code->GetBufferPointer(),code->GetBufferSize()};
                ThrowIfFailed(device->CreateComputePipelineState(&state,IID_PPV_ARGS(&pso)));
            };
            compile("Generate",generate);
            compile("Veins",veins);
            compile("ApplyEdits",apply);
            // Shared by successive submissions in queue order.
            scratch=Buffer(device.Get(),D3D12_HEAP_TYPE_DEFAULT,5*Count);
            for (auto& s : slots) {
                const auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
                ThrowIfFailed(device->CreateCommandAllocator(type,IID_PPV_ARGS(&s.allocator)));
                ThrowIfFailed(device->CreateCommandList(0,type,s.allocator.Get(),nullptr,IID_PPV_ARGS(&s.cmd)));
                ThrowIfFailed(s.cmd->Close());
                s.upload=Buffer(device.Get(),D3D12_HEAP_TYPE_UPLOAD,sizeof(Input));
                s.readback=Buffer(device.Get(),D3D12_HEAP_TYPE_READBACK,Timestamps+QueryCount*sizeof(UINT64));
            }
        }

        ~Impl() {
            // Shutdown only. Normal collection always polls.
            if (submitted>collected) fence->SetEventOnCompletion(submitted,nullptr);
        }

        std::shared_ptr<GpuBlocks> Acquire() {
            if (free->empty()) {
                constexpr UINT pageBytes=D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
                auto page=Buffer(device.Get(),D3D12_HEAP_TYPE_DEFAULT,pageBytes);
                for (UINT at=0; at<pageBytes; at+=Count)
                    free->emplace_back(new GpuBlocks{page,at});
            }
            auto slot=std::move(free->back());
            free->pop_back();
            return {slot.release(),[pool=std::weak_ptr<FreeList>(free)](GpuBlocks* p) {
                // Keep a small reserve. Distant pages must be reclaimable
                // after a teleport or a switch back to CPU generation.
                if (const auto list=pool.lock(); list && list->size()<SpareSlices) list->emplace_back(p);
                else delete p;
            }};
        }

        void Record(Result result, Profiling::GenerationProbe* probe) {
            if (submitted+recorded-collected>=slots.size() || result.sites.size()>32)
                throw std::logic_error("GPU terrain queue capacity exceeded");
            auto& batch=slots[submitted%slots.size()];
            auto& s=slots[(submitted+recorded)%slots.size()];
            const auto base=FirstCell(result.ticket.coord);
            const auto w=result.surface->world;
            const Constants constants{base,w.seed,int(w.generatorVersion),w.minY,w.seaLevel,w.amplitude,
                w.noiseStep,w.tunnelWidth,UINT(result.sites.size()),UINT(!result.originals.empty()),
                {FirstRegion(base.x),FirstRegion(base.y),FirstRegion(base.z)}};
            Input input{};
            for (unsigned i=0; i<256; ++i) {
                const auto& c=result.surface->columns[i];
                auto& row=input.columns[i];
                row[0]=c.y;
                row[1]=c.baseY;
                row[2]=c.soilDepth | (int(c.top)<<8) | (int(c.subsoil)<<16);
                row[3]=c.displacement | (c.cover<<8);
            }
            for (unsigned i=0; i<constants.plants; ++i) {
                const auto& plant=result.sites[i];
                auto& row=input.sites[i];
                row[0]=plant.x; row[1]=plant.y; row[2]=plant.z;
                row[3]=plant.trunk | (plant.pine<<4) | (plant.extra<<5);
            }
            for (const auto& edit : result.originals)
                input.edits[edit.cell]=static_cast<unsigned char>(unsigned(edit.type)+1);
            const D3D12_RANGE noRead{0,0};
            void* data=nullptr;
            ThrowIfFailed(s.upload->Map(0,&noRead,&data));
            std::memcpy(data,&input,constants.hasEdits ? sizeof(input) : offsetof(Input,edits));
            s.upload->Unmap(0,nullptr);

            s.output=Acquire();
            s.result=std::move(result);
            auto* cmd=batch.cmd.Get();
            if (!recorded) {
                ThrowIfFailed(batch.allocator->Reset());
                ThrowIfFailed(cmd->Reset(batch.allocator.Get(),nullptr));
                if (probe) probe->BeginGeneration(cmd);
            }
            cmd->SetPipelineState(generate.Get());
            auto* output=s.output->buffer.Get();
            const auto stamp=[&](UINT i) { cmd->EndQuery(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,i); };
            const auto order=[&](ID3D12Resource* resource) {
                auto b=CD3DX12_RESOURCE_BARRIER::UAV(resource);
                cmd->ResourceBarrier(1,&b);
            };
            cmd->SetComputeRootSignature(root.Get());
            cmd->SetComputeRoot32BitConstants(0,15,&constants,0);
            cmd->SetComputeRootShaderResourceView(1,s.upload->GetGPUVirtualAddress());
            cmd->SetComputeRootUnorderedAccessView(2,scratch->GetGPUVirtualAddress());
            cmd->SetComputeRootUnorderedAccessView(3,output->GetGPUVirtualAddress()+s.output->offset);
            stamp(0);
            cmd->Dispatch(2,2,1);
            order(scratch.Get());
            if (w.HasFeatures() && base.y+15>w.minY && base.y<=w.seaLevel+w.amplitude-4) {
                cmd->SetPipelineState(veins.Get());
                cmd->Dispatch(1,1,1);
                order(scratch.Get());
            }
            stamp(1);
            cmd->SetPipelineState(apply.Get());
            cmd->Dispatch(16,1,1);
            order(output);
            stamp(2);
            auto barrier=CD3DX12_RESOURCE_BARRIER::Transition(output,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                             D3D12_RESOURCE_STATE_COPY_SOURCE);
            cmd->ResourceBarrier(1,&barrier);
            cmd->CopyBufferRegion(s.readback.Get(),0,output,s.output->offset,Count);
            if (constants.hasEdits) {
                barrier=CD3DX12_RESOURCE_BARRIER::Transition(scratch.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                                           D3D12_RESOURCE_STATE_COPY_SOURCE);
                cmd->ResourceBarrier(1,&barrier);
                cmd->CopyBufferRegion(s.readback.Get(),Count,scratch.Get(),4*Count,Count);
            }
            stamp(3);
            cmd->ResolveQueryData(queries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,QueryCount,s.readback.Get(),Timestamps);
            // The next chunk may share this page and always reuses scratch.
            // Re-establish COMMON explicitly within the batch, since decay
            // only occurs between ExecuteCommandLists calls.
            const auto common=D3D12_RESOURCE_STATE_COMMON;
            const auto copy=D3D12_RESOURCE_STATE_COPY_SOURCE;
            const auto uav=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            const D3D12_RESOURCE_BARRIER end[]{
                CD3DX12_RESOURCE_BARRIER::Transition(output,copy,common),
                CD3DX12_RESOURCE_BARRIER::Transition(scratch.Get(),constants.hasEdits ? copy : uav,common)
            };
            cmd->ResourceBarrier(2,end);
            ++recorded;
        }

        void Submit(Profiling::GenerationProbe* probe) {
            if (!recorded) return;
            auto* cmd=slots[submitted%slots.size()].cmd.Get();
            if (probe) probe->EndGeneration(cmd);
            ThrowIfFailed(cmd->Close());
            ID3D12CommandList* lists[]{cmd};
            queue->ExecuteCommandLists(1,lists);
            ThrowIfFailed(queue->Signal(fence.Get(),submitted+recorded));
            submitted+=recorded;
            recorded=0;
        }

        std::optional<Result> Pop() {
            if (collected==submitted) return {};
            const auto done=fence->GetCompletedValue();
            if (done==UINT64_MAX) ThrowIfFailed(device->GetDeviceRemovedReason());
            if (done<=collected) return {};
            auto& s=slots[collected++%slots.size()];
            auto result=std::move(s.result);
            result.preparedForGpu=false;
            void* data=nullptr;
            ThrowIfFailed(s.readback->Map(0,nullptr,&data));
            VoxelChunk::Cells ids;
            std::memcpy(ids.data(),data,Count);
            for (auto& edit : result.originals)
                edit.type=static_cast<BlockType*>(data)[Count+edit.cell];
            UINT64 ticks[QueryCount];
            std::memcpy(ticks,static_cast<char*>(data)+Timestamps,sizeof(ticks));
            const D3D12_RANGE noWrite{0,0};
            s.readback->Unmap(0,&noWrite);
            result.generateMs=Profiling::GpuElapsedMs(ticks[0],ticks[1],frequency);
            result.editMs=Profiling::GpuElapsedMs(ticks[1],ticks[2],frequency);
            result.transferMs=Profiling::GpuElapsedMs(ticks[2],ticks[3],frequency);
            result.readbackBytes=result.originals.empty() ? Count : 2*Count;
            result.blocks=VoxelChunk::Pack(ids);
            s.output->water=UINT(std::count(ids.begin(),ids.end(),BlockType::Water));
            result.generated=std::move(s.output);
            return result;
        }
    };

    GpuGenerator::GpuGenerator(ID3D12CommandQueue* graphics) : impl_(std::make_unique<Impl>(graphics)) {}
    GpuGenerator::~GpuGenerator() = default;
    unsigned GpuGenerator::Outstanding() const { return unsigned(impl_->submitted-impl_->collected); }
    void GpuGenerator::Record(GenerationQueue::Result prepared, Profiling::GenerationProbe* probe) {
        impl_->Record(std::move(prepared),probe);
    }
    void GpuGenerator::Submit(Profiling::GenerationProbe* probe) { impl_->Submit(probe); }
    std::optional<GenerationQueue::Result> GpuGenerator::Pop() { return impl_->Pop(); }
}
