#include "BlockTiles.h"
#include <DirectXTex.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

namespace Voxels {
    namespace {
        struct ComScope {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            ~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
        };

        // Each quadrant has extra paint beyond the repeat. Find a low-contrast
        // cut through that overlap instead of blurring a strip across the tile.
        constexpr int Side = TileSide;
        constexpr int Overlap = 96;
        constexpr int Pitch = Side + Overlap;

        void Join(TilePixels& pixels, bool vertical) {
            const auto at = [&](int row, int x) -> Texel& {
                return pixels[vertical ? x * Pitch + row : row * Pitch + x];
            };
            const int rows = vertical ? Side : Pitch;
            std::vector<int> previous(rows * Overlap);
            std::array<int, Overlap> cost{}, next{};
            for (int row = 0; row < rows; ++row) {
                for (int x = 0; x < Overlap; ++x) {
                    const auto best = std::min_element(cost.begin() + std::max(x-1, 0),
                                                       cost.begin() + std::min(x+2, Overlap));
                    previous[row * Overlap + x] = int(best - cost.begin());
                    next[x] = *best;
                    for (int c = 0; c < 3; ++c) {
                        int d = at(row,x)[c] - at(row,x+Side)[c];
                        next[x] += d*d;
                    }
                }
                cost = next;
            }
            int cut = int(std::min_element(cost.begin(), cost.end()) - cost.begin());
            for (int row = rows-1; row >= 0; --row) {
                for (int x = 0; x < cut; ++x)
                    at(row,x) = at(row,x+Side);
                cut = previous[row * Overlap + cut];
            }
        }

        TilePixels Extract(const DirectX::Image& image, unsigned quadrant, Tile layer) {
            const size_t cell = image.width / 2;
            const size_t margin = (cell - Pitch) / 2;
            const size_t left = (quadrant % 2) * cell + margin;
            const size_t top = (quadrant / 2) * cell + margin;
            TilePixels pixels(Pitch * Pitch);
            for (int y = 0; y < Pitch; ++y)
                std::memcpy(&pixels[y * Pitch], image.pixels + (top+y)*image.rowPitch + left*4, Pitch*4);

            const bool cap = layer == Tile::GrassSide || layer == Tile::SnowSide;
            const bool rings = layer == Tile::Rings;
            // Side faces have a cap only along the top. Log ends stay centered.
            if (!rings) Join(pixels, false);
            if (!cap && !rings) Join(pixels, true);
            TilePixels result(Side * Side);
            for (int y = 0; y < Side; ++y) {
                const int v = cap ? y : (y + Overlap/2) % (rings ? Pitch : Side);
                for (int x = 0; x < Side; ++x) {
                    const int u = (x + Overlap/2) % (rings ? Pitch : Side);
                    Texel p = pixels[v * Pitch + u];
                    if (layer == Tile::Leaves) p[3] = p[1] < 32 ? 0 : 255;
                    else if (layer == Tile::Water) p[3] = 116;
                    else p[3] = 255;
                    result[y * Side + x] = p;
                }
            }
            return result;
        }

        void ReadAtlas(TileSet& tiles, const char* name, const std::array<Tile,4>& map) {
            const std::string path = std::string("Data/Textures/Blocks/") + name + ".png";
            DirectX::ScratchImage atlas;
            const auto flags = DirectX::WIC_FLAGS_FORCE_RGB | DirectX::WIC_FLAGS_IGNORE_SRGB;
            if (FAILED(DirectX::LoadFromWICFile(std::wstring(path.begin(), path.end()).c_str(), flags,
                                               nullptr, atlas)))
                throw std::runtime_error("Cannot load block textures from " + path);
            const auto& image = *atlas.GetImage(0,0,0);
            if (image.format != DXGI_FORMAT_R8G8B8A8_UNORM || image.width != image.height ||
                image.width % 2 || image.width < 2*Pitch)
                throw std::runtime_error("Expected a square 2x2 RGB atlas of at least "
                                         + std::to_string(2*Pitch) + " px in " + path);
            for (unsigned q = 0; q < map.size(); ++q)
                tiles[unsigned(map[q])] = Extract(image, q, map[q]);
        }
    }

    TileSet BuildTiles(bool stage6) {
        // DirectXTex reuses its WIC factory across atlas loads.
        thread_local ComScope com;
        if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE)
            throw std::runtime_error("Cannot initialize the block texture decoder");
        TileSet tiles;
        ReadAtlas(tiles, "terrain", {Tile::Sand, Tile::Stone, Tile::Dirt, Tile::Grass});
        ReadAtlas(tiles, "forest", {Tile::Bark, Tile::Rings, Tile::Leaves, Tile::Ore});
        ReadAtlas(tiles, "surface", {Tile::Snow, Tile::Water, Tile::GrassSide, Tile::SnowSide});
        tiles[unsigned(Tile::GrassBase)] = tiles[unsigned(stage6 ? Tile::Grass : Tile::Dirt)];
        if (stage6) tiles[unsigned(Tile::GrassSide)] = tiles[unsigned(Tile::Grass)];
        return tiles;
    }
}
