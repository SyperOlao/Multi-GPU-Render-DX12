//
// Created by SyperOlao on 17.12.2026.
//

#include "VoxelRaycast.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Voxels {

    std::optional<VoxelHit> Raycast(
        const VoxelChunk &chunk,
        const DirectX::SimpleMath::Vector3 &origin,
        const DirectX::SimpleMath::Vector3 &direction) {
        const int n = VoxelChunk::Size;
        constexpr double inf = std::numeric_limits<double>::infinity();
        constexpr float borders = 0.5f;
        const double o[3] = {origin.x + borders, origin.y + borders, origin.z + borders};
        const double d[3] = {direction.x, direction.y, direction.z};
        if (d[0] == 0 && d[1] == 0 && d[2] == 0) {
            return std::nullopt;
        }

        double enter = 0.0f;
        double leave = inf;
        for (int a = 0; a < 3; ++a) {
            if (d[a] == 0.0f) {
                if (o[a] < 0.0f || o[a] >= n) {
                    return std::nullopt;
                }
                continue;
            }
            const double t0 = -o[a] / d[a];
            const double t1 = (n - o[a]) / d[a];
            enter = std::max(enter, std::min(t0, t1));
            leave = std::min(leave, std::max(t0, t1));
            if (enter >= leave) {
                return std::nullopt;
            }
        }

        int cell[3], step[3];
        double next[3], delta[3];
        for (int a = 0; a < 3; ++a) {
            const double p = o[a] + enter * d[a];
            const int index = d[a] < 0 ? static_cast<int>(std::ceil(p)) - 1 : static_cast<int>(std::floor(p));
            cell[a] = std::clamp(index, 0, n - 1);
            step[a] = (d[a] > 0) - (d[a] < 0);
            if (step[a] == 0.0f) {
                next[a] = delta[a] = inf;
                continue;
            }
            const int boundary = cell[a] + (step[a] > 0 ? 1 : 0);
            next[a] = (boundary - o[a]) / d[a];
            delta[a] = 1.0 / std::abs(d[a]);
        }

        std::optional<Cell> previous;
        for (;;) {
            const Cell current{cell[0], cell[1], cell[2]};
            if (chunk.IsSolid(current.x, current.y, current.z)) {
                return VoxelHit{current, previous};
            }
            const double t = std::min({next[0], next[1], next[2]});
            if (t >= leave)
                return std::nullopt;
            int crossed = 0;
            const double tolerance = 1e-12 * std::max(1.0, std::abs(t));
            for (int a = 0; a < 3; ++a) {
                if (next[a] > t + tolerance)
                    continue;
                cell[a] += step[a];
                if (cell[a] < 0 || cell[a] >= n)
                    return std::nullopt;
                next[a] += delta[a];
                ++crossed;
            }
            if (crossed == 1)
                previous = current;
            else
                previous.reset();
        }
    }
}
