#include "App/VoxelOptions.h"
#include "Rendering/GpuMesher.h"
#include "Rendering/GpuGenerator.h"
#include "Surface.h"
#include "Voxels/VoxelTerrain.h"
#include "Voxels/TerrainStream.h"
#include "Voxels/VoxelRaycast.h"
#include "d3dUtil.h"
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>
#include <string_view>

namespace {
    using namespace Voxels;
    using namespace VoxelTest;
    using namespace PEPEngine::Utils;
    using Mesh = GeometryGenerator::MeshData;

    // Run the production dispatch and indirect draw on a direct queue without a window.
    // Stream output catches bad command counts, vertex ordering and UVs as well as bad masks.
    class Capture {
        static constexpr UINT MaxBytes = 6 * GpuMesher::MaxQuads * sizeof(Vertex);
        static_assert(sizeof(Vertex) == 44);
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12InfoQueue> messages;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> cmd;
        ComPtr<ID3D12Fence> fence;
        UINT64 serial = 0;
        ComPtr<ID3D12RootSignature> root;
        ComPtr<ID3D12PipelineState> pso;
        ComPtr<ID3D12Resource> stream, readback;
        std::unique_ptr<GpuMesher> mesher;

        void Pipeline() {
            CD3DX12_ROOT_PARAMETER param;
            param.InitAsShaderResourceView(0, 3, D3D12_SHADER_VISIBILITY_VERTEX);
            const CD3DX12_ROOT_SIGNATURE_DESC desc(1, &param, 0, nullptr,
                                                  D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT);
            ComPtr<ID3DBlob> blob, code, error;
            ThrowIfFailed(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr));
            ThrowIfFailed(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                       IID_PPV_ARGS(&root)));
            auto hr = D3DCompileFromFile(L"tests/Capture.hlsl", nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                         "VS", "vs_5_1", 0, 0, &code, &error);
            if (error) std::cerr << static_cast<const char*>(error->GetBufferPointer());
            ThrowIfFailed(hr);
            const D3D12_SO_DECLARATION_ENTRY outputs[] = {
                {0,"POSITION",0,0,3,0}, {0,"NORMAL",0,0,3,0}, {0,"TEXCOORD",0,0,2,0}, {0,"TANGENT",0,0,3,0}
            };
            const UINT stride = sizeof(Vertex);
            D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
            state.pRootSignature = root.Get();
            state.VS = {code->GetBufferPointer(), code->GetBufferSize()};
            state.StreamOutput = {outputs, 4, &stride, 1, D3D12_SO_NO_RASTERIZED_STREAM};
            state.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
            state.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
            state.DepthStencilState = CD3DX12_DEPTH_STENCIL_DESC(D3D12_DEFAULT);
            state.DepthStencilState.DepthEnable = false;
            state.SampleMask = UINT_MAX;
            state.SampleDesc.Count = 1;
            state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            ThrowIfFailed(device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&pso)));
        }

        void Validate() {
            if (!messages) return;
            bool failed = false;
            for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
                SIZE_T size = 0;
                messages->GetMessage(i, nullptr, &size);
                std::vector<char> storage(size);
                auto* msg = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                ThrowIfFailed(messages->GetMessage(i, msg, &size));
                if (msg->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) {
                    std::cerr << msg->pDescription << '\n';
                    failed = true;
                }
            }
            messages->ClearStoredMessages();
            Check(!failed, "D3D12 validation failed");
        }

    public:
        explicit Capture(bool hardware) {
            ComPtr<ID3D12Debug> debug;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
            ComPtr<IDXGIFactory4> factory;
            ComPtr<IDXGIAdapter> warp;
            ThrowIfFailed(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
            if (!hardware) ThrowIfFailed(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
            ThrowIfFailed(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
            if (debug) ThrowIfFailed(device.As(&messages));
            std::cout << (hardware ? "Hardware" : "WARP") << ", debug layer " << (debug ? "on" : "off") << '\n';
            D3D12_COMMAND_QUEUE_DESC desc{};
            ThrowIfFailed(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)));
            ThrowIfFailed(device->CreateCommandAllocator(desc.Type, IID_PPV_ARGS(&allocator)));
            ThrowIfFailed(device->CreateCommandList(0, desc.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&cmd)));
            ThrowIfFailed(cmd->Close());
            ThrowIfFailed(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
            const CD3DX12_HEAP_PROPERTIES gpu(D3D12_HEAP_TYPE_DEFAULT), cpu(D3D12_HEAP_TYPE_READBACK);
            const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(MaxBytes + 8);
            ThrowIfFailed(device->CreateCommittedResource(&gpu, D3D12_HEAP_FLAG_NONE, &buffer,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&stream)));
            ThrowIfFailed(device->CreateCommittedResource(&cpu, D3D12_HEAP_FLAG_NONE, &buffer,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));
            mesher = std::make_unique<GpuMesher>(device.Get());
            Pipeline();
            Validate();
        }

        void Submit() {
            ThrowIfFailed(cmd->Close());
            ID3D12CommandList* lists[]{cmd.Get()};
            queue->ExecuteCommandLists(1, lists);
            ThrowIfFailed(queue->Signal(fence.Get(), ++serial));
            ThrowIfFailed(fence->SetEventOnCompletion(serial, nullptr));
            ThrowIfFailed(device->GetDeviceRemovedReason());
            Validate();
        }

        ID3D12CommandQueue* Queue() const { return queue.Get(); }

        void TestMeshPool() {
            VoxelChunk block;
            block.SetBlock(1,1,1,BlockType::Stone);
            const GpuMeshInput input(ChunkNeighbors{block});
            std::vector<GpuBuild> jobs;
            const auto batch=[&](int count) {
                ThrowIfFailed(allocator->Reset());
                ThrowIfFailed(cmd->Reset(allocator.Get(),nullptr));
                for (int i=0;i<count;++i) jobs.push_back(mesher->Record(cmd.Get(),input,true));
                Check(mesher->PoolSize()==16,"Free mesh buffers were not reused");
                mesher->TrimPool(0);
                Check(mesher->PoolSize()==16,"Reclaimed a live mesh");
                Submit();
            };
            batch(16);
            const auto retained=jobs.front().mesh;
            jobs.clear();
            mesher->TrimPool(16);
            Check(mesher->PoolSize()==16,"Lost the reserve for the next strip");
            batch(15);
            for (const auto& job : jobs) Check(job.mesh!=retained,"Reused a live draw buffer");
            jobs.clear();
            mesher->TrimPool(2);
            Check(mesher->PoolSize()==12,"Routine reclaim did not respect the release budget");
            mesher->TrimPool(0);
            Check(mesher->PoolSize()==1,"Pressure must release only unreferenced buffers");
        }

        Mesh Run(const ChunkNeighbors& chunk, bool merge, UINT expected, UINT capacity = GpuMesher::MaxQuads,
                 std::shared_ptr<const GpuBlocks> generated = {}, ChunkLod lod = {}) {
            ThrowIfFailed(allocator->Reset());
            ThrowIfFailed(cmd->Reset(allocator.Get(), nullptr));
            const GpuMeshInput input(chunk,generated,lod);
            auto job = mesher->Record(cmd.Get(),input,merge,capacity);
            if (generated) {
                Check(job.generated==generated && input.UploadBytes()==sizeof(MeshHeader)+6*256,
                      "GPU center re-uploaded from CPU");
                cmd->CopyBufferRegion(readback.Get(),0,job.mesh->buffer.Get(),
                                      GpuMesher::HeaderOffset+sizeof(MeshHeader),input.blocks.size());
            }
            Submit();
            if (generated) {
                const GpuMeshInput reference(chunk);
                void* bytes=nullptr;
                const D3D12_RANGE read{0,reference.blocks.size()}, noWrite{0,0};
                ThrowIfFailed(readback->Map(0,&read,&bytes));
                const bool equal=!std::memcmp(bytes,reference.blocks.data(),reference.blocks.size());
                if (!equal) {
                    const auto* ids=static_cast<BlockType*>(bytes);
                    for (int i=0, shown=0; i<int(reference.blocks.size()) && shown<8; ++i) {
                        if (ids[i]==reference.blocks[i]) continue;
                        std::cerr << "LOD " << lod.level << " mask " << lod.detailed << " cell "
                                  << i/324-1 << ',' << i/18%18-1 << ',' << i%18-1 << " expected "
                                  << int(reference.blocks[i]) << " got " << int(ids[i]) << '\n';
                        ++shown;
                    }
                }
                readback->Unmap(0,&noWrite);
                Check(equal,"GPU padded IDs differ from CPU center or halo");
            }
            std::vector<UINT> water;
            const auto h = job.ReadHeader(water);
            ThrowIfFailed(allocator->Reset());
            ThrowIfFailed(cmd->Reset(allocator.Get(), nullptr));
            cmd->CopyBufferRegion(stream.Get(), MaxBytes, job.transfer->upload.Get(), 0, 8);
            const auto transition = [&](D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
                auto b = CD3DX12_RESOURCE_BARRIER::Transition(stream.Get(), before, after);
                cmd->ResourceBarrier(1, &b);
            };
            transition(D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_STREAM_OUT);
            D3D12_STREAM_OUTPUT_BUFFER_VIEW view{stream->GetGPUVirtualAddress(), MaxBytes,
                                                  stream->GetGPUVirtualAddress() + MaxBytes};
            cmd->SetGraphicsRootSignature(root.Get());
            cmd->SetPipelineState(pso.Get());
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            cmd->SOSetTargets(0, 1, &view);
            const auto leaves = h.draw[0].InstanceCount;
            job.mesh->Draw(cmd.Get(), 0, Surface::Opaque, leaves + h.draw[1].InstanceCount);
            job.mesh->Draw(cmd.Get(), 0, Surface::Cutout, leaves);
            job.mesh->Draw(cmd.Get(), 0, Surface::Translucent, 0);
            cmd->SOSetTargets(0, 0, nullptr);
            transition(D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
            cmd->CopyResource(readback.Get(), stream.Get());
            Submit();
            UINT count = 0;
            for (const auto& draw : h.draw) {
                Check(draw.VertexCountPerInstance == 6 && !draw.StartInstanceLocation &&
                      !draw.StartVertexLocation && (!h.overflow || draw.InstanceCount == 0),
                      "Incorrect per-pass indirect range");
                count += draw.InstanceCount;
            }
            Check(count <= capacity && water.size() == h.draw[0].InstanceCount, "Invalid command count");
            if (expected > capacity) {
                Check(h.overflow == 1 && h.attempted == expected && !count, "Overflow submitted partial geometry");
            } else {
                Check(!h.overflow && h.attempted == count && count <= expected, "Quad counter mismatch");
                if (!merge) Check(count == expected, "Face culling lost faces");
            }

            std::vector<Vertex> vertices(6 * count);
            void* ptr = nullptr;
            const D3D12_RANGE noWrite{0,0};
            ThrowIfFailed(readback->Map(0, nullptr, &ptr));
            UINT bytes = 0;
            std::memcpy(&bytes, static_cast<char*>(ptr) + MaxBytes, sizeof(bytes));
            if (count) std::memcpy(vertices.data(), ptr, vertices.size()*sizeof(Vertex));
            readback->Unmap(0, &noWrite);
            Check(bytes == vertices.size()*sizeof(Vertex), "ExecuteIndirect produced wrong stream length");

            Mesh result;
            const auto box = GeometryGenerator{}.CreateBox(1, 1, 1, 0);
            for (UINT i = 0; i < count; ++i) {
                const auto* v = vertices.data() + 6*i;
                const auto layer = static_cast<Tile>(v->TangentU.x);
                Check((layer == Tile::Water) == (i >= count-water.size()) &&
                      (layer == Tile::Leaves) == (i >= h.draw[2].InstanceCount && i < count-water.size()),
                      "Wrong pass for texture");
                const auto normal = v->Normal;
                const auto center = (v[0].Position + v[2].Position) * 0.5f;
                const auto size = Vector3::Max(v[0].Position, v[2].Position) - Vector3::Min(v[0].Position, v[2].Position);
                const Vector2 uvSize{normal.x ? size.z : size.x, normal.y ? size.z : size.y};
                UINT face = 0;
                while (face < 6 && box.Vertices[4*face].Normal != normal) ++face;
                Check(face < 6, "Invalid quad normal");
                for (int j = 0; j < 6; ++j) {
                    const UINT corner = box.Indices32[j];
                    const auto& ref = box.Vertices[4*face + corner];
                    if (v[j].Normal != normal || v[j].Position != center + ref.Position*size ||
                        v[j].TexCord != ref.TexCord*uvSize || v[j].TangentU != v[0].TangentU) {
                        const auto p = center + ref.Position*size;
                        const auto uv = ref.TexCord*uvSize;
                        const auto a = v[j].Position;
                        std::cerr << "Face " << face << ", vertex " << j << ": "
                                  << a.x << ' ' << a.y << ' ' << a.z << " uv " << v[j].TexCord.x << ' '
                                  << v[j].TexCord.y << " expected " << p.x << ' ' << p.y << ' ' << p.z
                                  << " uv " << uv.x << ' ' << uv.y << '\n';
                        throw std::runtime_error("Quad winding, UV orientation or material mismatch");
                    }
                    result.Indices32.push_back(4*i + corner);
                }
                for (int j : {0, 1, 2, 5}) result.Vertices.push_back(v[j]);
            }
            auto copy = result;
            Check(SurfaceRanges::Partition(copy).water == water, "Packed water differs from drawn rectangles");
            return result;
        }
    };

    // Faces() discards both the partition and the draw order. At an edge
    // with equal depth, the first triangle determines the normal used by SSAO.
    void CheckDrawOrder(const Mesh& gpu, Mesh cpu) {
        auto captured = gpu;
        const auto ranges = SurfaceRanges::Partition(cpu);
        const auto actual = SurfaceRanges::Partition(captured);
        Check(ranges.opaque == actual.opaque && ranges.leaves == actual.leaves &&
              ranges.water == actual.water && gpu.Vertices.size() == cpu.Vertices.size(),
              "GPU passes differ from CPU");
        for (std::size_t i = 0; i < cpu.Indices32.size(); ++i) {
            const auto& a = gpu.Vertices[gpu.Indices32[i]];
            const auto& b = cpu.Vertices[cpu.Indices32[i]];
            Check(a.Position == b.Position && a.Normal == b.Normal && a.TexCord == b.TexCord &&
                  a.TangentU == b.TangentU, "GPU vertex data or draw order differs from CPU");
        }
    }

    void TestGeneration(Capture& capture) {
        const auto backend=std::make_shared<GpuGenerator>(capture.Queue());
        auto config=Common::VoxelOptions::Parse("--seed 17").config;
        TerrainStream stream(config);
        VoxelWorld region({},{});
        Check(!stream.SetGpuGeneration(region,true,false) && !stream.GpuGeneration(),"Missing GPU fallback");
        stream.SetGenerator(backend);
        Check(stream.SetGpuGeneration(region,true,false),"Cannot enable GPU generation");
        unsigned chunks=0, meshes=0;
        const auto compare=[&](ChunkCoord center, bool mesh) {
            const ChunkCoord lo{center.x-1,center.y-1,center.z-1}, hi{center.x+1,center.y+1,center.z+1};
            stream.Open(region,config);
            stream.Move(region,lo,hi);
            FinishGeneration(stream,region,true);
            VoxelWorld reference(lo,hi);
            VoxelTerrain::Fill(reference,config.world);
            for (const auto& [c,state] : region.Chunks()) {
                Check(state.generated!=nullptr,"CPU fallback during GPU comparison");
                ++chunks;
                for (int i=0; i<VoxelChunk::Volume; ++i) {
                    const auto p=GlobalCell(c,i);
                    if (region.GetBlock(p)!=reference.GetBlock(p)) {
                        std::cerr << "Version " << config.world.generatorVersion << " seed " << config.world.seed
                                  << " cell " << p.x << ',' << p.y << ',' << p.z
                                  << " expected " << int(reference.GetBlock(p)) << " got " << int(region.GetBlock(p)) << '\n';
                        Check(false,"GPU terrain ID mismatch");
                    }
                }
            }
            if (!mesh) return;
            const auto checkMeshes=[&] {
                const auto ref=reference.Neighbors(center);
                const auto expected=Faces(VoxelMesher::BuildGreedyMeshing(ref),ref.center);
                const auto c=region.Neighbors(center);
                const auto& source=region.Chunks().at(center).generated;
                Check(source!=nullptr,"Lost GPU source");
                for (const bool merge : {false,true}) {
                    const auto cpu=merge ? VoxelMesher::BuildBinaryGreedy(c) : VoxelMesher::BuildCulling(c);
                    const auto gpu=capture.Run(c,merge,UINT(expected.size()),GpuMesher::MaxQuads,source);
                    Check(Faces(cpu,c.center)==expected && Faces(gpu,c.center)==expected,
                          "Unit faces differ after GPU generation");
                    CheckDrawOrder(gpu,cpu);
                    ++meshes;
                }
            };
            checkMeshes();
            // The edit of the adjacent chunk must change the halo, without
            // invalidating the immutable center. Two edits share one packed word.
            const auto p=FirstCell(center);
            for (const Cell q : {Cell{p.x-1,p.y+5,p.z+2},Cell{p.x,p.y+5,p.z+2},Cell{p.x,p.y+5,p.z+3}}) {
                const auto old=reference.GetBlock(q);
                const auto type=old==BlockType::Air ? BlockType::Wood : BlockType::Air;
                Check(stream.Edit(region,q,type) && reference.SetBlock(q,type),"Boundary edit");
                if (q.x<p.x) checkMeshes();
            }
            Check(!region.Chunks().at(center).generated,"Edited center still bound to old GPU buffer");
            stream.Reload(region);
            FinishGeneration(stream,region,true);
            checkMeshes();
            for (int level : {1,2}) {
                region.SelectLods({center.x-(level==1 ? 4 : 8),center.y,center.z},
                                  2,config.world.minY,config.world.maxY);
                const auto& state=region.Chunks().at(center);
                VoxelChunk scratch;
                const auto reduced=region.MeshNeighbors(center,scratch);
                const auto cpu=VoxelMesher::BuildBinaryGreedy(reduced);
                const auto expected=Faces(cpu,reduced.center);
                const auto lod=ChunkLod::Invariant(state.blocks) ? ChunkLod{} : state.lod;
                const auto gpu=capture.Run(reduced,true,UINT(expected.size()),GpuMesher::MaxQuads,
                                           state.generated,lod);
                Check(Faces(gpu,reduced.center)==expected,"GPU LOD seam mismatch");
                CheckDrawOrder(gpu,cpu);
                ++meshes;
            }
            for (const auto& [c,entries] : stream.Edits()) {
                const auto initial=VoxelTerrain::Generate(c,config.world);
                for (const auto& [cell,edit] : entries)
                    Check(!edit.pending && edit.original==initial[cell],"Unedited ID readback mismatch");
            }
            stream.ClearEdits();
        };
        for (unsigned version=1; version<=5; ++version) {
            config.world.generatorVersion=version;
            for (auto seed : {17u,0u,UINT32_MAX}) {
                config.world.seed=seed;
                compare(version==5 ? Locate(Lake).chunk : Locate(Tree).chunk,seed==17);
            }
        }
        config.world.seed=17;
        compare(Locate(Vein).chunk,true);
        compare(Locate(Arch).chunk,true);
        config.world.seaLevel=-1;
        config.world.noiseStep=2;
        config.world.entrancePercent=100;
        compare({-2000000,-1,2000000},true);
        config.world.noiseStep=256;
        compare({INT_MAX/16-1,-4,INT_MIN/16+1},false);
        config.world.generatorVersion=1;
        compare({INT_MIN/16+1,0,INT_MAX/16-1},false);
        std::cout << "GPU generation: " << chunks << " chunks, " << chunks*4096
                  << " IDs, " << meshes << " padded buffers and meshes OK\n";

        config=Common::VoxelOptions::Parse("--seed 17").config;
        stream.Open(region,config);
        stream.Move(region,{0,0,0},{1,0,0});
        FinishGeneration(stream,region,true);
        const Cell edge{15,15,7};
        const auto before=region.GetBlock(edge);
        const auto after=before==BlockType::Stone ? BlockType::Ore : BlockType::Stone;
        Check(stream.SetGpuGeneration(region,false,true),"Switch to CPU");
        stream.Pump(region);
        Check(stream.Sample(region,edge).block==before,"Lost previous DDA snapshot");
        Check(stream.Edit(region,edge,after),"Edit while switching");
        const auto hit=Raycast(region,{15,17,7},{0,-1,0});
        Check(hit && hit->block==edge,"DDA did not see edited snapshot while switching");
        Check(stream.SetGpuGeneration(region,true,true),"Switch to GPU");
        FinishGeneration(stream,region,true);
        Check(region.GetBlock(edge)==after && region.Chunks().at({}).generated,"Lost edit in flight");
        const auto submit=[&] {
            stream.Reload(region);
            const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while (!backend->Outstanding()) {
                Check(std::chrono::steady_clock::now()<limit,"No pending GPU readback");
                stream.Pump(region);
                std::this_thread::yield();
            }
        };
        stream.Move(region,{},{});
        submit();
        Check(stream.Edit(region,edge,BlockType::Leaves),"Pending GPU revision");
        Check(FinishGeneration(stream,region,true)>0 && region.GetBlock(edge)==BlockType::Leaves,
              "Old GPU readback overwrote a newer edit");
        submit();
        Check(stream.SetGpuGeneration(region,false,true),"Cancel GPU readback");
        Check(FinishGeneration(stream,region,true)>0 && region.GetBlock(edge)==BlockType::Leaves &&
              !region.Chunks().at({}).generated,"Stale GPU ticket published after CPU switch");

        // Return through a prefetched layer, then change the seed with
        // a readback for the old world still in flight.
        config.view.radiusXZ=config.view.radiusY=0;
        stream.UpdateView(config);
        stream.SetGpuGeneration(region,true,true);
        stream.Follow(region,{});
        FinishGeneration(stream,region,true);
        const auto cached=region.Chunks().at({}).generated;
        stream.Follow(region,{1,0,0});
        stream.Follow(region,{});
        Check(cached && region.Chunks().at({}).generated==cached &&
              region.GetBlock(edge)==BlockType::Leaves,"Lost prefetched GPU snapshot");
        FinishGeneration(stream,region,true);
        submit();
        ++config.world.seed;
        stream.Open(region,config);
        Check(FinishGeneration(stream,region,true)>0 &&
              region.Chunks().at({}).blocks==VoxelChunk::Pack(VoxelTerrain::Generate({},config.world)),
              "Readback crossed world identity");
        std::cout << "Generator switches with pending readback and boundary edits OK\n";
    }

    void Test(Capture& gpu) {
        const auto compare = [&](const ChunkNeighbors& chunk) {
            const auto greedy = VoxelMesher::BuildGreedyMeshing(chunk);
            const auto expected = Faces(greedy, chunk.center);
            const auto count = static_cast<UINT>(expected.size());
            const auto culled = gpu.Run(chunk, false, count);
            const auto merged = gpu.Run(chunk, true, count);
            Check(Faces(culled, chunk.center) == expected, "GPU culling differs from CPU Greedy");
            Check(Faces(merged, chunk.center) == expected, "GPU merge differs from CPU Greedy");
            CheckDrawOrder(culled, VoxelMesher::BuildCulling(chunk));
            CheckDrawOrder(merged, VoxelMesher::BuildBinaryGreedy(chunk));
            return merged.Indices32.size()/6;
        };

        VoxelChunk air, full = Pattern(true), checker = Pattern(false), single;
        single.SetBlock(0, 15, 7, BlockType::Stone);
        Check(compare({single}) == 6, "Single block");
        Check(compare({full}) == 6, "Full chunk did not merge");
        Check(compare({full, &full}) == 5, "Chunk seam");
        compare({full, &checker, &checker, &checker, &checker, &checker, &checker});
        Check(compare({full, &full, &full, &full, &full, &full, &full}) == 0, "Occluded chunk");
        Check(compare({checker}) == 12288, "Checkerboard capacity");
        Check(compare({air, &full}) == 0, "Empty chunk after checkerboard");
        for (bool merge : {false,true}) gpu.Run({checker}, merge, 12288, 17);

        // Exercise the high texture bits on all six faces, plus both owners of a seam.
        VoxelChunk::Cells tiles{};
        for (const auto type : PlaceableBlocks) {
            tiles.fill(type);
            const auto uniform = VoxelChunk::Pack(tiles);
            Check(compare({uniform}) == 6, "Uniform material did not merge");
            // Force overflow with only one active pass, including water and foliage.
            gpu.Run({uniform},true,6,5);
            gpu.Run({uniform},false,6*16*16,5);
            compare({uniform, &full, &checker});
        }
        VoxelChunk shared;
        shared.SetBlock(2, 1, 0, BlockType::Snow);
        shared.SetBlock(3, 1, 0, BlockType::Dirt);
        Check(compare({shared}) == 10, "Different materials sharing the same bottom texture merged");

        for (int i = 0; i < VoxelChunk::Volume; ++i)
            tiles[i] = (i / 256 + i / 16 % 16 + i % 16) % 2 ? BlockType::Stone : BlockType::Water;
        const auto alternating = VoxelChunk::Pack(tiles);
        Check(compare({alternating}) == 13056, "Maximum mixed-material surface");
        for (bool merge : {false,true}) gpu.Run({alternating}, merge, 13056, 13055);
        std::cout << MaterialCount << " materials, " << TileCount << " texture layers, "
                  << GpuMesher::MaxQuads << " max quads OK\n";

        // A wider second row can cover the first run. Both partitions can
        // have two top quads, so counts and unit faces alone cannot catch this.
        VoxelChunk ledge;
        for (int x = 2; x <= 4; ++x) {
            if (x != 4) ledge.SetBlock(x, 3, 4, BlockType::Grass);
            ledge.SetBlock(x, 3, 5, BlockType::Grass);
        }
        compare({ledge});
        ledge.SetBlock(1, 3, 5, BlockType::Grass);
        ledge.SetBlock(4, 3, 4, BlockType::Dirt);
        compare({ledge});

        std::mt19937 rng{17};
        VoxelChunk sides[7];
        for (int i = 0; i < 5; ++i) {
            for (auto& side : sides) {
                VoxelChunk::Cells cells{};
                for (auto& cell : cells) cell = static_cast<BlockType>(rng() % BlockCount);
                side = VoxelChunk::Pack(cells);
            }
            compare({sides[0], &sides[1], &sides[2], &sides[3], &sides[4], &sides[5], &sides[6]});
        }
        WorldConfig config;
        config.world.minY = -48;
        config.world.maxY = 48;
        config.world.seaLevel = 39;
        config.view.radiusXZ = config.view.radiusY = 1;
        TerrainStream stream(config);
        VoxelWorld region{{0,0,0},{0,0,0}};
        stream.Reload(region);
        stream.Follow(region,{});
        FinishGeneration(stream,region);
        for (ChunkCoord dir : {ChunkCoord{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,1}}) {
            const auto edge = [](int d) { return d < 0 ? 0 : d > 0 ? 15 : 8; };
            const Cell p{edge(dir.x),edge(dir.y),edge(dir.z)};
            Check(stream.Edit(region,p,BlockType::Air), "Excavate seam");
            Check(compare(region.Neighbors({})) == 5 && compare(region.Neighbors(dir)) == 2, "Open GPU seam");
            Check(stream.Edit(region,p,BlockType::Stone), "Close seam");
            Check(compare(region.Neighbors({})) == 0 && compare(region.Neighbors(dir)) == 1, "Closed GPU seam");
            stream.Follow(region,{-dir.x,-dir.y,-dir.z});
            FinishGeneration(stream,region);
            Check(compare(region.Neighbors({})) == 1, "Departing GPU neighbor");
            stream.Follow(region,{});
            FinishGeneration(stream,region);
            Check(compare(region.Neighbors({})) == 0, "Returning GPU neighbor");
        }
        std::cout << "3D streaming: 6 seams OK\n";
        {
            const auto settings=Common::VoxelOptions::Parse("--seed 17").config.world;
            for (auto point : {Lake,Entrance,Tree}) {
                const auto c=Locate(point).chunk;
                VoxelWorld pair{c,{c.x+1,c.y,c.z}};
                VoxelTerrain::Fill(pair,settings);
                for (int d : {3,6,7,5,2}) {
                    pair.SelectLods({c.x-d,c.y,c.z},2,settings.minY,settings.maxY);
                    for (const auto& [q,state] : pair.Chunks()) {
                        VoxelChunk scratch;
                        compare(pair.MeshNeighbors(q,scratch));
                    }
                }
            }
            std::cout << "LOD transitions: lake, cave and land OK\n";
        }
        {
            auto settings = Common::VoxelOptions::Parse("").config.world;
            settings.generatorVersion = WorldSettings::BiomeVersion;
            VoxelWorld area{{-2,-1,-1},{2,2,1}};
            VoxelTerrain::Fill(area,settings);
            for (Cell p : {Cell{-32,9,-16},{-16,10,28},{16,11,12},{32,23,24}}) {
                const auto c = Locate(p).chunk;
                compare(area.Neighbors(c));
                compare(area.Neighbors({c.x,c.y-1,c.z}));
            }
            std::cout << "Biome terrain: 4 surfaces and lower neighbors OK\n";
        }
        {
            auto settings = Common::VoxelOptions::Parse("--seed 17").config.world;
            settings.generatorVersion = WorldSettings::CaveVersion;
            for (const Cell p : {Arch,Entrance,Tunnel}) {
                const auto c = Locate(p).chunk;
                VoxelWorld area{{c.x-2,c.y-2,c.z-2},{c.x+2,c.y+1,c.z+1}};
                VoxelTerrain::Fill(area,settings);
                Check(!area.IsSolid(p), "Cave waypoint obstructed");
                compare(area.Neighbors(c));
                compare(area.Neighbors({c.x,c.y-1,c.z}));
                compare(area.Neighbors({c.x-1,c.y,c.z}));
                compare(area.Neighbors({c.x+1,c.y,c.z}));
                compare(area.Neighbors({c.x,c.y,c.z-1}));
            }
            std::cout << "Arch, cave entrance and vertical tunnel seam OK\n";
        }
        {
            auto settings = Common::VoxelOptions::Parse("--seed 17").config.world;
            settings.generatorVersion = WorldSettings::FeatureVersion;
            VoxelWorld area{{-3,-3,-2},{1,2,1}};
            VoxelTerrain::Fill(area,settings);
            Check(area.GetBlock(Tree)==BlockType::Wood && area.GetBlock(Crown)==BlockType::Leaves &&
                  area.GetBlock(Shrub)==BlockType::Leaves && area.GetBlock(Vein)==BlockType::Ore, "Feature route");
            const auto checkSeams = [&] {
                for (int x : {-2,-1})
                    for (int y : {0,1})
                        for (int z : {-1,0}) compare(area.Neighbors({x,y,z}));
                compare(area.Neighbors(Locate(Shrub).chunk));
                for (int y : {-2,-1}) compare(area.Neighbors({0,y,0}));
            };
            checkSeams();
            Check(area.SetBlock(Crown,BlockType::Air) && area.SetBlock(Vein,BlockType::Air), "Feature edits");
            checkSeams();
            std::cout << "Tree across eight chunks, shrub and ore seam before and after edits OK\n";
        }
        {
            const auto settings = Common::VoxelOptions::Parse("--seed 17").config.world;
            VoxelWorld area{{-4,-2,1},{-2,1,2}};
            VoxelTerrain::Fill(area,settings);
            Check(area.GetBlock(Lake)==BlockType::Water && area.GetBlock(Pool)==BlockType::Water, "Water route");
            for (int x : {-4,-3,-2})
                for (int y : {-2,-1,0})
                    for (int z : {1,2}) compare(area.Neighbors({x,y,z}));
            for (auto type : {BlockType::Stone,BlockType::Water,BlockType::Leaves,BlockType::Air}) {
                Check(area.SetBlock(Lake,type), "Water seam edit");
                for (const ChunkCoord c : {ChunkCoord{-3,0,2},{-4,0,2},{-3,0,1}}) compare(area.Neighbors(c));
            }
            VoxelChunk mixed;
            mixed.SetBlock(1,1,1,BlockType::Stone);
            mixed.SetBlock(2,1,1,BlockType::Leaves);
            mixed.SetBlock(3,1,1,BlockType::Water);
            Check(compare({mixed})==16, "Three-pass overflow fixture");
            for (bool merge : {false,true}) gpu.Run({mixed},merge,16,15);
            std::cout << "Lake, underwater seams and overflow in all three passes OK\n";
        }
        for (int radius : {1, 3}) {
            VoxelWorld world{{-radius,0,-radius},{radius-1,0,radius-1}};
            VoxelTerrain::Fill(world);
            std::size_t merged = 0;
            for (const auto& pair : world.Chunks()) merged += compare(world.Neighbors(pair.first));
            std::cout << world.Chunks().size() << " terrain chunks: " << merged << " merged quads\n";
            const int y = VoxelTerrain::Height(0, 1, VoxelTerrain::DefaultSeed) - 1;
            world.SetBlock({0, y, 1}, BlockType::Air);
            compare(world.Neighbors({0,0,0}));
            compare(world.Neighbors({-1,0,0}));
            if (radius == 1) {
                for (auto seed : {0u, 42u, 12345u}) {
                    VoxelTerrain::Fill(world, seed);
                    for (const auto& pair : world.Chunks()) compare(world.Neighbors(pair.first));
                }
            }
        }
    }
}

int main(int argc, char** argv) {
    try {
        Capture gpu(argc == 2 && std::string_view(argv[1]) == "--hardware");
        gpu.TestMeshPool();
        TestGeneration(gpu);
        Test(gpu);
        std::cout << "GPU meshing and ExecuteIndirect OK\n";
        return 0;
    } catch (const PEPEngine::Utils::DxException& e) {
        std::wcerr << e.ToString() << L'\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    }
    return 1;
}
