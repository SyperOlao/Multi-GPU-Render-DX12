#pragma once
#include "VoxelChunk.h"
#include "WorldSettings.h"
#include <array>
#include <cstdint>

namespace Voxels {
    enum class Biome : std::uint8_t { Plains, Forest, Desert, SnowyMountains };

    // Immutable generated surface. All climate values are normalized to 0..255.
    // The top ground cell is y, before vegetation. VoxelTerrain::Height returns y+1.
    struct SurfaceColumn {
        std::int16_t y;
        std::uint8_t temperature, humidity, slope, soilDepth;
        Biome biome;
        BlockType top, subsoil;
        std::array<std::uint8_t,4> weights;
        std::uint8_t elevation;

        // Version 3 keeps the density parameters even when an entrance lowers y.
        std::int16_t baseY = 0;
        std::uint8_t displacement = 0, cover = 0;

        // Stratigraphy only. Version 3 tests the rock/void field before applying it.
        BlockType Material(int cellY, int minY) const {
            if (cellY < minY || cellY > y) return BlockType::Air;
            if (cellY == y) return top;
            return y - cellY <= soilDepth ? subsoil : BlockType::Stone;
        }

        // One uint per column for the debug pixel shader, independent of mesh topology.
        std::uint32_t DebugValue() const {
            return elevation | (std::uint32_t(temperature) << 8) | (std::uint32_t(humidity) << 16) |
                   (std::uint32_t(biome) << 24);
        }
    };

    struct SurfaceTile {
        static constexpr int Side = VoxelChunk::Size;
        int chunkX, chunkZ;
        WorldSettings world;
        std::array<SurfaceColumn,Side*Side> columns;
        const SurfaceColumn& At(int x, int z) const { return columns[x*Side+z]; }
    };
}
