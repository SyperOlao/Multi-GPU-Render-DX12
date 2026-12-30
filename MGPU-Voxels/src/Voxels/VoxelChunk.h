#pragma once
#include "BlockRegistry.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Voxels {
    namespace Detail {
        // Indices address the sorted local palette. No allocation for a uniform chunk.
        class ChunkIndices {
        public:
            unsigned Get(unsigned cell) const {
                if (!bits_) return 0;
                const auto bit = cell * bits_;
                return (bytes_[bit / 8] >> (bit % 8)) & ((1u << bits_) - 1);
            }
            void Set(unsigned cell, unsigned value);
            void Reset(unsigned states, unsigned volume);
            bool Uniform() const { return bits_ == 0; }
            bool SameWidth(const ChunkIndices& other) const { return bits_==other.bits_; }
            std::size_t Bytes() const { return bytes_.capacity(); }
            bool operator==(const ChunkIndices& other) const { return bytes_ == other.bytes_; }

        private:
            unsigned bits_ = 0;
            std::vector<std::uint8_t> bytes_;
        };
    }

    // Parameterizing the ID range lets tests exercise 8-bit storage without
    // registering fictitious materials or accepting invalid IDs in the renderer.
    template<unsigned TypeCount>
    class BasicVoxelChunk {
        static_assert(TypeCount >= 1 && TypeCount <= 256);
        using Counts = std::array<std::uint16_t, TypeCount>;
        using Slots = std::array<std::uint8_t, TypeCount>;

    public:
        static constexpr int Size = 16;
        static constexpr int Volume = Size * Size * Size;
        using Cells = std::array<BlockType, Volume>;

        static BasicVoxelChunk Pack(const Cells& cells) {
            BasicVoxelChunk chunk;
            chunk.counts_.fill(0);
            for (const auto type : cells) {
                const auto id = static_cast<unsigned>(type);
                if (id >= TypeCount) throw std::invalid_argument("Invalid block type");
                ++chunk.counts_[id];
            }
            const auto slots = chunk.BuildPalette();
            if (!chunk.Uniform())
                for (int i = 0; i < Volume; ++i)
                    chunk.indices_.Set(i, slots[static_cast<unsigned>(cells[i])]);
            return chunk;
        }

        bool Uniform() const { return indices_.Uniform(); }
        bool operator==(const BasicVoxelChunk& other) const {
            return palette_ == other.palette_ && indices_ == other.indices_;
        }

        BlockType GetBlock(int x, int y, int z) const {
            return Contains(x,y,z) ? palette_[indices_.Get(Offset(x,y,z))] : BlockType::Air;
        }

        bool SetBlock(int x, int y, int z, BlockType type) {
            const auto id = static_cast<unsigned>(type);
            if (!Contains(x,y,z) || id >= TypeCount) return false;
            const auto cell = Offset(x,y,z);
            const auto old = static_cast<unsigned>(palette_[indices_.Get(cell)]);
            if (old == id) return false;

            if (!counts_[id] || counts_[old] == 1) {
                // A slot appears or disappears, even if the bit width stays the same.
                BasicVoxelChunk next;
                next.counts_ = counts_;
                ++next.counts_[id];
                --next.counts_[old];
                const auto slots = next.BuildPalette();
                if (Uniform() && slots[old]==0) {
                    // A first drop in air already has zeroes in every other slot.
                    next.indices_.Set(cell,slots[id]);
                } else if (id==TypeCount-1 && counts_[old]>1 && indices_.SameWidth(next.indices_)) {
                    // Appending the last material (water) preserves all live indices.
                    next.indices_=std::move(indices_);
                    next.indices_.Set(cell,slots[id]);
                } else if (!next.Uniform()) {
                    for (int i = 0; i < Volume; ++i) {
                        const auto source = static_cast<unsigned>(palette_[indices_.Get(i)]);
                        next.indices_.Set(i, slots[i == cell ? id : source]);
                    }
                }
                *this = std::move(next);
            } else {
                ++counts_[id];
                --counts_[old];
                const auto slot = std::find(palette_.begin(), palette_.end(), type);
                indices_.Set(cell, static_cast<unsigned>(slot - palette_.begin()));
            }
            return true;
        }

        bool IsSolid(int x, int y, int z) const { return GetBlock(x,y,z) != BlockType::Air; }
        void SetSolid(int x, int y, int z, bool solid) {
            SetBlock(x, y, z, solid ? BlockType::Grass : BlockType::Air);
        }
        bool Empty() const { return counts_[0] == Volume; }
        bool FullyOpaque() const {
            return !counts_[0] && !counts_[static_cast<unsigned>(BlockType::Leaves)] && !HasWater();
        }
        bool HasWater() const { return counts_[static_cast<unsigned>(BlockType::Water)] != 0; }
        std::size_t IndexBytes() const { return indices_.Bytes(); }

    private:
        static bool Contains(int x, int y, int z) {
            return x >= 0 && x < Size && y >= 0 && y < Size && z >= 0 && z < Size;
        }
        static int Offset(int x, int y, int z) { return (x * Size + y) * Size + z; }

        Slots BuildPalette() {
            Slots slots{};
            unsigned size = 0;
            for (unsigned id = 0; id < TypeCount; ++id) {
                if (!counts_[id]) continue;
                slots[id] = static_cast<std::uint8_t>(size);
                palette_[size++] = static_cast<BlockType>(id);
            }
            indices_.Reset(size, Volume);
            return slots;
        }

        Counts counts_{Volume};
        std::array<BlockType, TypeCount> palette_{};
        Detail::ChunkIndices indices_;
    };

    using VoxelChunk = BasicVoxelChunk<BlockCount>;
}
