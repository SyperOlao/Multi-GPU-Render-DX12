#pragma once
#include "Voxels/VoxelMesher.h"
#include "Voxels/TerrainStream.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace VoxelTest {
    using namespace Voxels;
    // Version 3, seed 17, default terrain settings.
    inline constexpr Cell Arch{81,24,80}, Entrance{-22,5,35}, Tunnel{11,-16,-13};
    // Version 4, seed 17. Crown is diagonally across three chunk seams from Tree.
    inline constexpr Cell Tree{-17,11,-2}, Crown{-16,16,0}, Shrub{2,11,-2}, Vein{2,-16,8};
    // Version 5. A shallow lake crossing X and Z, and a deep column crossing Y.
    inline constexpr Cell Lake{-48,7,32}, Pool{-22,7,32};

    inline void Check(bool ok, const char* message) {
        if (!ok) throw std::runtime_error(message);
    }

    // Test harness only. Production invokes Pump once per frame without polling.
    inline unsigned FinishGeneration(TerrainStream& stream, VoxelWorld& world, bool includeRing = false) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        unsigned stale = 0;
        while (includeRing ? !stream.Idle() : stream.ActivePending() != 0) {
            Check(std::chrono::steady_clock::now() < deadline, "Terrain generation timed out");
            const auto stats = stream.Pump(world, false, includeRing);
            stale += stats.stale;
            Check(stats.started <= TerrainStream::StartsPerFrame &&
                  stats.prefetched <= TerrainStream::PrefetchPerFrame &&
                  stats.applied + stats.stale <= TerrainStream::ResultsPerFrame, "Terrain frame limit");
            Check(stream.InFlight() <= GenerationQueue::MaxJobs &&
                  stream.InFlight() * GenerationQueue::BytesPerJob <= GenerationQueue::MaxBytes, "Terrain queue limit");
            std::this_thread::yield();
        }
        return stale;
    }

    // Expand each rectangle to (cell, normal, texture slice) for a direct surface comparison.
    using Face = std::array<int, 7>;
    inline std::vector<Face> Faces(const GeometryGenerator::MeshData& mesh, const VoxelChunk& chunk) {
        std::vector<Face> faces;
        Check(mesh.Vertices.size() % 4 == 0 && mesh.Indices32.size() == mesh.Vertices.size() / 4 * 6,
              "Invalid quad layout");
        for (std::size_t i = 0; i < mesh.Vertices.size(); i += 4) {
            const auto& a = mesh.Vertices[i];
            const auto& c = mesh.Vertices[i+2];
            const int layer = static_cast<int>(a.TangentU.x);
            for (int corner = 0; corner < 4; ++corner)
                Check(mesh.Vertices[i+corner].TangentU.x == layer, "Mixed layers within one quad");
            const auto lo = Vector3::Min(a.Position, c.Position) - a.Normal * 0.5f + Vector3{0.5f, 0.5f, 0.5f};
            const auto extent = Vector3::Max(a.Position, c.Position) - Vector3::Min(a.Position, c.Position);
            const int width = std::max(1, static_cast<int>(extent.x));
            const int height = std::max(1, static_cast<int>(extent.y));
            const int depth = std::max(1, static_cast<int>(extent.z));
            const auto uv = c.TexCord - a.TexCord;
            Check(std::abs(uv.x * uv.y) == width * height * depth, "Texture stretching");
            for (int x = 0; x < width; ++x)
                for (int y = 0; y < height; ++y)
                    for (int z = 0; z < depth; ++z) {
                        const int px = static_cast<int>(lo.x) + x;
                        const int py = static_cast<int>(lo.y) + y;
                        const int pz = static_cast<int>(lo.z) + z;
                        const auto type = chunk.GetBlock(px, py, pz);
                        Check(type != BlockType::Air && TextureLayer(type, static_cast<int>(a.Normal.y)) == layer,
                              "Face has wrong material or owner");
                        faces.push_back({px, py, pz, static_cast<int>(a.Normal.x), static_cast<int>(a.Normal.y),
                                         static_cast<int>(a.Normal.z), layer});
                    }
        }
        std::sort(faces.begin(), faces.end());
        return faces;
    }

    inline VoxelChunk Pattern(bool full) {
        constexpr int n = VoxelChunk::Size;
        VoxelChunk::Cells cells{};
        for (int i = 0; i < VoxelChunk::Volume; ++i)
            if (full || (i/(n*n) + i/n%n + i%n) % 2 == 0) cells[i] = BlockType::Grass;
        return VoxelChunk::Pack(cells);
    }
}
