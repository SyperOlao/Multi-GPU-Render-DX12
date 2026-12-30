#pragma once
#include "Voxels/BlockRegistry.h"
#include <vector>

namespace Voxels {
    constexpr unsigned TileSide = 512;
    constexpr unsigned IconSide = 16;
    static_assert(IconSide <= TileSide && (IconSide & (IconSide-1)) == 0 && (TileSide & (TileSide-1)) == 0);
    using Texel = std::array<std::uint8_t, 4>;
    using TilePixels = std::vector<Texel>;
    using TileSet = std::array<TilePixels, TileCount>;
    using TileIcons = std::array<std::array<Texel, IconSide * IconSide>, TileCount>;

    // Independent RGBA layers, one repeat per block even on merged quads.
    TileSet BuildTiles(bool stage6);
}
