#include "App/VoxelOptions.h"
#include "Rendering/GpuMesher.h"
#include "Surface.h"
#include "Voxels/VoxelTerrain.h"
#include "Voxels/TerrainStream.h"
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

        Mesh Run(const ChunkNeighbors& chunk, bool merge, UINT expected, UINT capacity = GpuMesher::MaxQuads) {
            ThrowIfFailed(allocator->Reset());
            ThrowIfFailed(cmd->Reset(allocator.Get(), nullptr));
            auto job = mesher->Record(cmd.Get(), GpuMeshInput(chunk), merge, capacity);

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
            job.mesh->Draw(cmd.Get(), 0);
            cmd->SOSetTargets(0, 0, nullptr);
            transition(D3D12_RESOURCE_STATE_STREAM_OUT, D3D12_RESOURCE_STATE_COPY_SOURCE);
            cmd->CopyResource(readback.Get(), stream.Get());
            // Buffers decay to COMMON on completion of ExecuteCommandLists.
            ThrowIfFailed(cmd->Close());
            ID3D12CommandList* lists[]{cmd.Get()};
            queue->ExecuteCommandLists(1, lists);
            ThrowIfFailed(queue->Signal(fence.Get(), ++serial));
            ThrowIfFailed(fence->SetEventOnCompletion(serial, nullptr));
            ThrowIfFailed(device->GetDeviceRemovedReason());
            Validate();

            const auto h = job.ReadHeader();
            const auto count = h.draw.InstanceCount;
            Check(h.draw.VertexCountPerInstance == 6 && !h.draw.StartVertexLocation && !h.draw.StartInstanceLocation,
                  "Incorrect indirect arguments");
            Check(h.commands == (count > 0) && count <= capacity, "Invalid command count");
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
            return result;
        }
    };

    // Faces() discards both the partition and the draw order. At an edge
    // with equal depth, the first triangle determines the normal used by SSAO.
    void CheckDrawOrder(const Mesh& gpu, const Mesh& cpu) {
        Check(gpu.Indices32 == cpu.Indices32 && gpu.Vertices.size() == cpu.Vertices.size(),
              "GPU Merge quad count or indices differ from CPU Greedy");
        for (std::size_t i = 0; i < gpu.Vertices.size(); ++i) {
            const auto& a = gpu.Vertices[i];
            const auto& b = cpu.Vertices[i];
            Check(a.Position == b.Position && a.Normal == b.Normal && a.TexCord == b.TexCord &&
                  a.TangentU == b.TangentU, "GPU Merge vertex data or draw order differs from CPU Greedy");
        }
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
            const auto settings = Common::VoxelOptions::Parse("").config.world;
            VoxelWorld area{{-2,-1,-1},{2,2,1}};
            VoxelTerrain::Fill(area,settings);
            for (Cell p : {Cell{-32,9,-16},{-16,10,28},{16,11,12},{32,23,24}}) {
                const auto c = Locate(p).chunk;
                compare(area.Neighbors(c));
                compare(area.Neighbors({c.x,c.y-1,c.z}));
            }
            std::cout << "Biome terrain: 4 surfaces and lower neighbors OK\n";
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
