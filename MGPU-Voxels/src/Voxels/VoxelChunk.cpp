#include "VoxelChunk.h"
#include <cassert>

namespace Voxels::Detail {
    void ChunkIndices::Reset(unsigned states, unsigned volume) {
        assert(states > 0 && states <= 256 && volume % 8 == 0);
        bits_ = states == 1 ? 0 : states <= 2 ? 1 : states <= 4 ? 2 : states <= 16 ? 4 : 8;
        bytes_ = std::vector<std::uint8_t>(volume * bits_ / 8);
    }

    void ChunkIndices::Set(unsigned cell, unsigned value) {
        assert(bits_ && value < (1u << bits_));
        const auto bit = cell * bits_;
        const auto shift = bit % 8;
        const auto mask = ((1u << bits_) - 1) << shift;
        auto& byte = bytes_[bit / 8];
        byte = static_cast<std::uint8_t>((byte & ~mask) | (value << shift));
    }
}
