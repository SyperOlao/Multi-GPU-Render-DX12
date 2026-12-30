#pragma once
#include <SimpleMath.h>
#include <tuple>
#include <vector>
#include "Voxels/ChunkCoord.h"

namespace Voxels {
    class VoxelWorld;
    struct WaterFace {
        unsigned word;
        // Drop in 1/128 blocks, one byte per corner in ExpandQuad order.
        unsigned drops = 0;
    };
    std::vector<WaterFace> ShapeWater(const VoxelWorld& world, ChunkCoord c,
                                      const std::vector<unsigned>& faces);

    // One instance in VoxelWater.hlsl. Coordinates are relative to the render
    // origin just like the transforms of the other voxel draws.
    struct WaterQuad {
        DirectX::SimpleMath::Vector3 origin;
        unsigned word;
        unsigned drops = 0;
        float visibility = 1.f;

        DirectX::SimpleMath::Vector3 Center() const {
            const auto face = (word >> 20) & 7;
            const float u = float(word & 15) + 0.5f * ((word >> 12) & 15);
            const float v = float((word >> 4) & 15) + 0.5f * ((word >> 16) & 15);
            const float p = float((word >> 8) & 15) + ((face & 1) ? 0.5f : -0.5f);
            using DirectX::SimpleMath::Vector3;
            auto center = face < 2 ? Vector3{p,v,u} : face < 4 ? Vector3{u,p,v} : Vector3{u,v,p};
            center.y -= ((drops&255)+((drops>>8)&255)+((drops>>16)&255)+(drops>>24)) / 512.f;
            return origin + center;
        }
    };
    static_assert(sizeof(WaterQuad) == 24);

    struct WaterDraw {
        WaterQuad quad;
        float depth;

        bool operator<(const WaterDraw& b) const {
            if (depth != b.depth) return depth > b.depth;
            // Scene traversal and GPU culling can both reorder equal-depth faces.
            const auto& a=quad.origin;
            const auto& other=b.quad.origin;
            if (a.x!=other.x) return a.x<other.x;
            if (a.y!=other.y) return a.y<other.y;
            if (a.z!=other.z) return a.z<other.z;
            return quad.word<b.quad.word;
        }
    };

    void SortWater(std::vector<WaterDraw>& draws);
}
