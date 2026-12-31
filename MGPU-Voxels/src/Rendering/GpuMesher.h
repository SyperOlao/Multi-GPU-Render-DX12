#pragma once
#include "Voxels/ChunkNeighbors.h"
#include "Voxels/ChunkLod.h"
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

    struct GpuBlocks;
    struct GpuMeshInput {
        static constexpr int Side = VoxelChunk::Size + 2;
        MeshHeader reset{};
        std::array<BlockType, Side * Side * Side> blocks{};
        std::shared_ptr<const GpuBlocks> generated;
        ChunkLod lod;
        static constexpr UINT MaxBytes = sizeof(MeshHeader) + Side*Side*Side;
        UINT UploadBytes() const { return generated ? sizeof(MeshHeader)+6*16*16 : MaxBytes; }
        explicit GpuMeshInput(const ChunkNeighbors& chunk, std::shared_ptr<const GpuBlocks> source = {},
                              ChunkLod detail = {});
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
        std::shared_ptr<const GpuBlocks> generated;
        UINT waterLimit = 0;
        UINT64 frequency = 0;
        // Only after the submission fence. Dry chunks transfer just the header.
        MeshHeader ReadHeader(std::vector<UINT>& water, double* meshMs = nullptr) const;
    };

    class GpuMesher {
    public:
        // One owner per interface. Alternating opaque and water cells expose
        // all 17 interfaces along a 16-cell line, including both ends.
        static constexpr UINT MaxQuads = 3 * (VoxelChunk::Size + 1) * VoxelChunk::Size * VoxelChunk::Size;
        static constexpr UINT HeaderOffset = MaxQuads * sizeof(UINT);

        std::size_t PoolSize() const { return meshes_.size(); }
        // A zero reserve requests immediate reclamation under memory pressure.
        void TrimPool(std::size_t reserve = 12);
        explicit GpuMesher(ID3D12Device* device);
        GpuBuild Record(ID3D12GraphicsCommandList* cmd, const GpuMeshInput& input,
                        bool merge, UINT capacity = MaxQuads, UINT64 frequency = 0);

    private:
        ComPtr<ID3D12Device> device_;
        ComPtr<ID3D12RootSignature> root_;
        ComPtr<ID3D12PipelineState> build_, finish_, halo_, reduce_;
        ComPtr<ID3D12CommandSignature> signature_;
        ComPtr<ID3D12Resource> mergeScratch_;
        ComPtr<ID3D12QueryHeap> stamps_;
        // Transfer buffers become reusable on publication. Meshes stay in
        // use until the last frame referencing that version is retired.
        std::vector<std::shared_ptr<const IndirectMesh>> meshes_;
        std::vector<std::shared_ptr<const MeshTransfer>> transfers_;
    };
}
