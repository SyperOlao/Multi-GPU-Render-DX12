#include "BlockTiles.h"
#include <algorithm>
#include <cstdlib>
#include <random>

namespace Voxels {
    namespace {
        Texel Color(int r, int g, int b, int shade) {
            const auto channel = [shade](int c) {
                return static_cast<std::uint8_t>(std::clamp(c + shade, 0, 255));
            };
            return {channel(r), channel(g), channel(b), 255};
        }
    }

    TileSet BuildTiles(bool stage6) {
        TileSet tiles{};
        const auto tile = [&](Tile layer) -> TilePixels& { return tiles[static_cast<unsigned>(layer)]; };
        std::mt19937 rng{17};
        const auto noise = [&] { return static_cast<int>(rng() % 39) - 19; };
        // Preserve the original three layers, including the random sample order.
        for (auto& p : tile(Tile::Grass)) p = Color(108, 157, 65, noise());
        for (auto& p : tile(Tile::Dirt))  p = Color(143, 95, 61, noise());
        for (auto& p : tile(Tile::Stone)) p = Color(133, 137, 143, noise());

        for (int x = 0; x < static_cast<int>(TileSide); ++x) {
            const int edge = 3 + rng() % 3;
            const int bark = (x % 5 == 0 ? -30 : x % 5 == 1 ? 18 : 0) + noise()/2;
            for (int y = 0; y < static_cast<int>(TileSide); ++y) {
                const auto i = y * TileSide + x;
                const auto dirt = tile(Tile::Dirt)[i];
                const auto grass = tile(Tile::Grass)[i];
                const int shade = noise();
                tile(Tile::Sand)[i] = Color(224, 199, 134, shade/2 + (rng()%23 == 0 ? -26 : 0));
                tile(Tile::Snow)[i] = Color(227, 242, 250, shade/3);
                tile(Tile::SnowSide)[i] = y < edge ? tile(Tile::Snow)[i] : dirt;
                tile(Tile::GrassSide)[i] = stage6 || y < edge ? grass : dirt;
                tile(Tile::GrassBase)[i] = stage6 ? grass : dirt;

                // Long vertical grain along the trunk and concentric end-grain bands.
                tile(Tile::Bark)[i] = Color(119, 78, 42, bark + shade/2);
                const int dx = std::abs(2*x - 15), dy = std::abs(2*y - 15);
                const int ring = std::max(dx,dy) + std::min(dx,dy)/3;
                tile(Tile::Rings)[i] = ring >= 15 ? tile(Tile::Bark)[i]
                    : Color(202, 155, 91, (ring % 5 < 2 ? -36 : 5) + shade/3);

                const int leaf = ((x + y/2) / 3 + y / 3) % 3;
                tile(Tile::Leaves)[i] = Color(50, 112, 47, leaf * 14 + shade);
                const int vein = (x + 2*y + (y/3)*4) % 16;
                tile(Tile::Ore)[i] = (vein < 3 || (vein == 3 && x%2)) && y%5 != 0
                    ? Color(220, 137, 69, shade) : tile(Tile::Stone)[i];
                const int wave = (y + ((x/4 + y/5) & 1)) % 5;
                tile(Tile::Water)[i] = Color(41, 136, 203, shade/3 + (wave == 0 ? 32 : 0));
            }
        }
        return tiles;
    }
}
