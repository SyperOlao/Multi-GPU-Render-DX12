#pragma once
#include <SimpleMath.h>
#include <tuple>

namespace Voxels {
    // One instance in VoxelWater.hlsl. Coordinates are relative to the render
    // origin just like the transforms of the other voxel draws.
    struct WaterQuad {
        DirectX::SimpleMath::Vector3 origin;
        unsigned word;

        DirectX::SimpleMath::Vector3 Center() const {
            const auto face = (word >> 20) & 7;
            const float u = float(word & 15) + 0.5f * ((word >> 12) & 15);
            const float v = float((word >> 4) & 15) + 0.5f * ((word >> 16) & 15);
            const float p = float((word >> 8) & 15) + ((face & 1) ? 0.5f : -0.5f);
            using DirectX::SimpleMath::Vector3;
            return origin + (face < 2 ? Vector3{p,v,u} : face < 4 ? Vector3{u,p,v} : Vector3{u,v,p});
        }
    };
    static_assert(sizeof(WaterQuad) == 16);

    struct WaterDraw {
        WaterQuad quad;
        float depth;

        bool operator<(const WaterDraw& b) const {
            if (depth != b.depth) return depth > b.depth;
            // Scene traversal and GPU culling can both reorder equal-depth faces.
            const auto key = [](const WaterQuad& q) {
                return std::tie(q.origin.x,q.origin.y,q.origin.z,q.word);
            };
            return key(quad) < key(b.quad);
        }
    };
}
