#pragma once
#include "Voxels/ChunkNeighbors.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <memory>
#include <vector>

namespace Voxels {
    using Microsoft::WRL::ComPtr;

    // CPU/HLSL contract in VoxelMeshing.hlsl. Uploading the zeroed header
    // also resets the counters before any thread can append a quad.
    struct MeshHeader {
        D3D12_DRAW_ARGUMENTS draw{};
        UINT attempted = 0, overflow = 0, commands = 0, padding = 0;
    };
    static_assert(sizeof(MeshHeader) == 32);

    struct GpuMeshInput {
        static constexpr int Side = VoxelChunk::Size + 2;
        MeshHeader reset{};
        std::array<BlockType, Side * Side * Side> blocks{};
        explicit GpuMeshInput(const ChunkNeighbors& chunk);
    };

    // The slot and every submitted frame keep a reference to their own version.
    struct IndirectMesh {
        ComPtr<ID3D12Resource> buffer;
        ComPtr<ID3D12CommandSignature> signature;
        void Draw(ID3D12GraphicsCommandList* cmd, UINT slot) const;
    };

    struct MeshTransfer {
        ComPtr<ID3D12Resource> upload, readback;
    };

    struct GpuBuild {
        std::shared_ptr<const IndirectMesh> mesh;
        std::shared_ptr<const MeshTransfer> transfer;
        MeshHeader ReadHeader() const; // Only after the submission fence.
    };

    class GpuMesher {
    public:
        // One owner per interface. Alternating opaque and water cells expose
        // all 17 interfaces along a 16-cell line, including both ends.
        static constexpr UINT MaxQuads = 3 * (VoxelChunk::Size + 1) * VoxelChunk::Size * VoxelChunk::Size;
        static constexpr UINT HeaderOffset = MaxQuads * sizeof(UINT);

        explicit GpuMesher(ID3D12Device* device);
        GpuBuild Record(ID3D12GraphicsCommandList* cmd, const GpuMeshInput& input,
                        bool merge, UINT capacity = MaxQuads);

    private:
        ComPtr<ID3D12Device> device_;
        ComPtr<ID3D12RootSignature> root_;
        ComPtr<ID3D12PipelineState> build_, finish_;
        ComPtr<ID3D12CommandSignature> signature_;
        ComPtr<ID3D12Resource> mergeScratch_;
        // Transfer buffers become reusable on publication. Meshes stay in
        // use until the last frame referencing that version is retired.
        std::vector<std::shared_ptr<const IndirectMesh>> meshes_;
        std::vector<std::shared_ptr<const MeshTransfer>> transfers_;
    };
}
