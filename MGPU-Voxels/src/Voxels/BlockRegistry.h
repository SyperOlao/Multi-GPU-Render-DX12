#pragma once
#include <array>
#include <cstdint>

namespace Voxels {
    // IDs are persistent. Local palette slots and texture slices are independent.
    enum class BlockType : std::uint8_t {
        Air = 0, Grass = 1, Dirt = 2, Stone = 3, Sand = 4, Snow = 5,
        Wood = 6, Leaves = 7, Ore = 8, Water = 9
    };

    enum class Tile : std::uint8_t {
        Grass, Dirt, Stone, Sand, Snow, Bark, Leaves, Ore, Water,
        GrassSide, GrassBase, SnowSide, Rings, Count
    };

    // The higher class owns the interface. Equal classes hide each other's faces.
    enum class Surface : std::uint8_t { Air, Translucent, Cutout, Opaque, Count };

    struct BlockDefinition {
        BlockType id;
        const wchar_t* name;
        Tile top, side, bottom;
        Surface surface;
        bool pickable;
        bool placeable;
    };

    inline constexpr BlockDefinition Blocks[] = {
        {BlockType::Air,    L"Воздух",    Tile::Count,  Tile::Count,     Tile::Count,     Surface::Air,         false, false},
        {BlockType::Grass,  L"Трава",     Tile::Grass,  Tile::GrassSide, Tile::GrassBase, Surface::Opaque,      true,  true},
        {BlockType::Dirt,   L"Земля",     Tile::Dirt,   Tile::Dirt,      Tile::Dirt,      Surface::Opaque,      true,  true},
        {BlockType::Stone,  L"Камень",    Tile::Stone,  Tile::Stone,     Tile::Stone,     Surface::Opaque,      true,  true},
        {BlockType::Sand,   L"Песок",     Tile::Sand,   Tile::Sand,      Tile::Sand,      Surface::Opaque,      true,  true},
        {BlockType::Snow,   L"Снег",      Tile::Snow,   Tile::SnowSide,  Tile::Dirt,      Surface::Opaque,      true,  true},
        {BlockType::Wood,   L"Древесина", Tile::Rings,  Tile::Bark,      Tile::Rings,     Surface::Opaque,      true,  true},
        {BlockType::Leaves, L"Листва",    Tile::Leaves, Tile::Leaves,    Tile::Leaves,    Surface::Cutout,      true,  true},
        {BlockType::Ore,    L"Руда",      Tile::Ore,    Tile::Ore,       Tile::Ore,       Surface::Opaque,      true,  true},
        {BlockType::Water,  L"Вода",      Tile::Water,  Tile::Water,     Tile::Water,     Surface::Translucent, true,  true},
    };
    inline constexpr unsigned BlockCount = sizeof(Blocks) / sizeof(Blocks[0]);
    inline constexpr unsigned MaterialCount = BlockCount - 1;
    inline constexpr unsigned TileCount = static_cast<unsigned>(Tile::Count);

    constexpr bool ValidRegistry() {
        for (unsigned i = 0; i < BlockCount; ++i) {
            const auto& b = Blocks[i];
            if (static_cast<unsigned>(b.id) != i || !b.name[0]) return false;
            if (i == 0) {
                if (b.pickable || b.placeable || b.surface != Surface::Air) return false;
            } else if (b.top >= Tile::Count || b.side >= Tile::Count || b.bottom >= Tile::Count ||
                       b.surface == Surface::Air || b.surface >= Surface::Count) return false;
        }
        return true;
    }
    static_assert(ValidRegistry(), "Invalid voxel ID, tile or surface");

    constexpr const BlockDefinition& Definition(BlockType type) {
        return Blocks[static_cast<unsigned>(type)];
    }

    constexpr bool VisibleFace(BlockType owner, BlockType neighbor) {
        return Definition(owner).surface > Definition(neighbor).surface;
    }

    constexpr unsigned TextureLayer(BlockType type, int normalY) {
        const auto& b = Definition(type);
        return static_cast<unsigned>(normalY > 0 ? b.top : normalY < 0 ? b.bottom : b.side);
    }

    inline constexpr auto PlaceableBlocks = [] {
        constexpr unsigned count = [] {
            unsigned n = 0;
            for (const auto& b : Blocks) if (b.placeable) ++n;
            return n;
        }();
        std::array<BlockType, count> ids{};
        unsigned i = 0;
        for (const auto& b : Blocks) if (b.placeable) ids[i++] = b.id;
        return ids;
    }();
}
