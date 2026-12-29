#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace Voxels {
    enum class BlockType : std::uint8_t { Air, Grass, Dirt, Stone };

    // Texture slices are stable across chunks, even when local palette slots differ.
    constexpr unsigned TextureLayer(BlockType type) {
        return static_cast<unsigned>(type) - 1;
    }

    class VoxelChunk {
    public:
        static constexpr int Size = 16;
        static constexpr int Volume = Size * Size * Size;

        using Cells = std::array<BlockType, Volume>;
        static VoxelChunk Pack(const Cells& cells);
        [[nodiscard]] bool Uniform() const { return bits_ == 0; }
        [[nodiscard]] bool operator==(const VoxelChunk& other) const {
            // Palettes are sorted by material ID and padding slots are zeroed.
            return palette_ == other.palette_ && indices_ == other.indices_;
        }

        [[nodiscard]] BlockType GetBlock(int x, int y, int z) const;
        bool SetBlock(int x, int y, int z, BlockType type);

        [[nodiscard]] bool IsSolid(int x, int y, int z) const {
            return GetBlock(x, y, z) != BlockType::Air;
        }

        void SetSolid(int x, int y, int z, bool solid) {
            SetBlock(x, y, z, solid ? BlockType::Grass : BlockType::Air);
        }

        [[nodiscard]] bool Empty() const { return counts_[0] == Volume; }
        [[nodiscard]] std::size_t IndexBytes() const { return indices_.capacity(); }

    private:
        static constexpr int TypeCount = static_cast<int>(BlockType::Stone) + 1;
        static_assert(TypeCount <= 4, "Packed voxel indices support up to four states");
        using Palette = std::array<BlockType, TypeCount>;
        using Counts = std::array<std::uint16_t, TypeCount>;

        [[nodiscard]] unsigned IndexAt(int cell) const;
        void Repack(const Counts& counts);

        // Counts use global BlockType IDs. Packed indices address the local palette.
        Counts counts_{Volume};
        Palette palette_{BlockType::Air};
        unsigned bits_ = 0;
        std::vector<std::uint8_t> indices_;
    };
}
