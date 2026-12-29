#pragma once
#include "Voxels/BlockRegistry.h"

namespace Voxels {
    constexpr unsigned TileSide = 16;
    using Texel = std::array<std::uint8_t, 4>;
    using TilePixels = std::array<Texel, TileSide * TileSide>;
    using TileSet = std::array<TilePixels, TileCount>;

    // Each layer is a complete, repeatable 16x16 RGBA texture.
    TileSet BuildTiles(bool stage6);
}
