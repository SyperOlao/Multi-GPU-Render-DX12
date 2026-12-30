#pragma once
#include "ChunkCoord.h"
#include "SurfaceTile.h"

namespace Voxels::TerrainFeatures {
    inline constexpr int MaxPlantHeight = 10;

    // The target is the chunk starting at base. Read only the original ground surface.
    void PlaceOre(Cell base, const SurfaceTile& tile, VoxelChunk::Cells& cells);
    void PlacePlants(Cell base, const SurfaceTile& tile, VoxelChunk::Cells& cells);
}
