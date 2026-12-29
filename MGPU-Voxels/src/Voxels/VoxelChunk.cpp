#include "VoxelChunk.h"
#include <algorithm>
#include <cassert>
#include <stdexcept>

namespace Voxels {
    namespace {
        bool Contains(int x, int y, int z) {
            constexpr int n = VoxelChunk::Size;
            return x >= 0 && x < n && y >= 0 && y < n && z >= 0 && z < n;
        }

        int Offset(int x, int y, int z) {
            return (x * VoxelChunk::Size + y) * VoxelChunk::Size + z;
        }

        void WriteIndex(std::vector<std::uint8_t>& data, unsigned bits, int cell, unsigned value) {
            const unsigned bit = cell * bits;
            const unsigned shift = bit % 8;
            const unsigned mask = ((1u << bits) - 1) << shift;
            auto& byte = data[bit / 8];
            byte = static_cast<std::uint8_t>((byte & ~mask) | (value << shift));
        }
    }

    VoxelChunk VoxelChunk::Pack(const Cells& cells) {
        VoxelChunk chunk;
        chunk.counts_.fill(0);
        for (const auto type : cells) {
            const auto id = static_cast<unsigned>(type);
            if (id >= TypeCount) throw std::invalid_argument("Invalid block type");
            ++chunk.counts_[id];
        }
        // Build the palette once instead of repacking when each material first appears.
        chunk.Repack(chunk.counts_);
        if (!chunk.Uniform()) {
            unsigned slots[TypeCount]{};
            for (int id = 0; id < TypeCount; ++id) {
                if (!chunk.counts_[id]) continue;
                const auto it = std::find(chunk.palette_.begin(), chunk.palette_.end(), static_cast<BlockType>(id));
                slots[id] = static_cast<unsigned>(it - chunk.palette_.begin());
            }
            for (int i = 0; i < Volume; ++i)
                WriteIndex(chunk.indices_, chunk.bits_, i, slots[static_cast<unsigned>(cells[i])]);
        }
        return chunk;
    }

    unsigned VoxelChunk::IndexAt(int cell) const {
        if (bits_ == 0) return 0;
        const unsigned bit = cell * bits_;
        return (indices_[bit / 8] >> (bit % 8)) & ((1u << bits_) - 1);
    }

    BlockType VoxelChunk::GetBlock(int x, int y, int z) const {
        if (!Contains(x, y, z)) return BlockType::Air;
        return palette_[IndexAt(Offset(x, y, z))];
    }

    void VoxelChunk::Repack(const Counts& counts) {
        Palette next{};
        unsigned slot[TypeCount]{};
        unsigned size = 0;
        for (int id = 0; id < TypeCount; ++id) {
            if (counts[id] == 0) continue;
            slot[id] = size;
            next[size++] = static_cast<BlockType>(id);
        }

        const unsigned bits = size == 1 ? 0 : size == 2 ? 1 : 2;
        std::vector<std::uint8_t> packed(Volume * bits / 8);
        if (bits != 0 && bits_ != 0) {
            for (int cell = 0; cell < Volume; ++cell) {
                const auto type = palette_[IndexAt(cell)];
                WriteIndex(packed, bits, cell, slot[static_cast<unsigned>(type)]);
            }
        } else if (bits != 0 && slot[static_cast<unsigned>(palette_[0])] == 1) {
            // The previous uniform material moved to slot 1.
            std::fill(packed.begin(), packed.end(), 0xff);
        }
        indices_.swap(packed);
        bits_ = bits;
        palette_ = next;
    }

    bool VoxelChunk::SetBlock(int x, int y, int z, BlockType type) {
        const auto id = static_cast<unsigned>(type);
        if (!Contains(x, y, z) || id >= TypeCount) return false;
        const int cell = Offset(x, y, z);
        const auto old = palette_[IndexAt(cell)];
        if (old == type) return false;

        auto counts = counts_;
        ++counts[id];
        const auto remaining = --counts[static_cast<unsigned>(old)];
        if (counts[id] == 1 || remaining == 0)
            Repack(counts);
        counts_ = counts;

        if (bits_ != 0) {
            const auto slot = std::find(palette_.begin(), palette_.end(), type);
            assert(slot != palette_.end());
            WriteIndex(indices_, bits_, cell, static_cast<unsigned>(slot - palette_.begin()));
        }
        return true;
    }
}
