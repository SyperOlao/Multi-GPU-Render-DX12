#pragma once
#include "ChunkCoord.h"
#include "SurfaceTile.h"

namespace Voxels::TerrainFeatures {
    inline constexpr int MaxPlantHeight = 10;

    // Roots can lie outside the target chunk. Both backends use the same
    // climate tests, clipping and deterministic region traversal.
    struct PlantSite {
        int x, y, z, trunk, pine, extra;
    };
    std::vector<PlantSite> PlantSites(Cell base, const SurfaceTile& tile);

    // The target is the chunk starting at base. Read only the original ground surface.
    void PlaceOre(Cell base, const SurfaceTile& tile, VoxelChunk::Cells& cells);
    void PlacePlants(Cell base, const SurfaceTile& tile, VoxelChunk::Cells& cells);
}
