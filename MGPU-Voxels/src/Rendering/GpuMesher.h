#pragma once
#include "Voxels/ChunkNeighbors.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <memory>
#include <vector>

namespace Voxels {
    using Microsoft::WRL::ComPtr;

    // Indexed by Surface - 1. Water occupies the prefix for asynchronous
    // collection of visible rectangles. Rendering uses the opposite order.
    struct MeshHeader {
        D3D12_DRAW_ARGUMENTS draw[3]{};
        UINT attempted = 0, overflow = 0, padding[2]{};
    };
    static_assert(sizeof(MeshHeader) == 64 && sizeof(D3D12_DRAW_ARGUMENTS) == 16);
    static_assert(unsigned(Surface::Translucent) == 1 && unsigned(Surface::Cutout) == 2 &&
                  unsigned(Surface::Opaque) == 3 && unsigned(Surface::Count) == 4);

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
        void Draw(ID3D12GraphicsCommandList* cmd, UINT slot, Surface surface, UINT firstQuad) const;
    };

    struct MeshTransfer {
        ComPtr<ID3D12Resource> upload, readback;
    };

    struct GpuBuild {
        std::shared_ptr<const IndirectMesh> mesh;
        std::shared_ptr<const MeshTransfer> transfer;
        UINT waterLimit = 0;
        // Only after the submission fence. Dry chunks transfer just the header.
        MeshHeader ReadHeader(std::vector<UINT>& water) const;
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
