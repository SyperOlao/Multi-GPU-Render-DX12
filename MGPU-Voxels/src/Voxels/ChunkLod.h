#pragma once
#include "ChunkCoord.h"
#include <algorithm>
#include <cstdint>
#include <set>

namespace Voxels {
    // A render snapshot. The authoritative palette still drives DDA, flow and saves.
    struct ChunkLod {
        int level = 0;
        int firstY = 0, endY = VoxelChunk::Size;
        std::uint64_t detailed = 0;

        // A 4^3 cell containing an edit (including a deletion) stays exact at both scales.
        static constexpr std::uint64_t DetailBit(int index) {
            static_assert(VoxelChunk::Size == 16);
            return std::uint64_t{1} << ((index/1024)*16 + (index/64%4)*4 + index/4%4);
        }

        // A completely opaque interior has no faces, even with multiple materials.
        static bool Invariant(const VoxelChunk& chunk) { return chunk.Uniform() || chunk.FullyOpaque(); }

        static int Select(ChunkCoord c, ChunkCoord camera, int previous, int maxLevel) {
            const int d = std::max({std::abs(c.x-camera.x),std::abs(c.y-camera.y),std::abs(c.z-camera.z)});
            // The one-chunk dead bands cannot touch, even on a diagonal or after a teleport.
            if (d <= 2 || (d == 3 && previous == 0)) return 0;
            if (d >= 7 || (d == 6 && previous == 2)) return maxLevel;
            return std::min(maxLevel,1);
        }

        // A teleport can leave a visible level 2 next to a ready level 0.
        // Delay just the dependent replacements, including chains. Ready
        // neighbors are committed together, so opposite swaps cannot deadlock.
        template<class Target, class Visible>
        static void FilterReady(std::set<ChunkCoord>& ready, Target target, Visible visible) {
            bool removed;
            do {
                removed=false;
                for (auto it=ready.begin();it!=ready.end();) {
                    const auto c=*it;
                    const int next=target(c);
                    bool blocked=false;
                    if (next!=1) for (int d : {-1,1}) {
                        for (auto q : {ChunkCoord{c.x+d,c.y,c.z},ChunkCoord{c.x,c.y+d,c.z},
                                       ChunkCoord{c.x,c.y,c.z+d}})
                            if (std::abs(next-visible(q))>1 && !ready.count(q)) blocked=true;
                    }
                    if (blocked) { it=ready.erase(it); removed=true; }
                    else ++it;
                }
            } while (removed);
        }

        VoxelChunk Reduce(const VoxelChunk& source) const;
    };
}
