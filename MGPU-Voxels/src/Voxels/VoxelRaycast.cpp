//
// Created by SyperOlao on 17.12.2026.
//

#include "VoxelRaycast.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Voxels {
    // Clip the ray's interval in this cell against the two sloping surface
    // triangles. Signed distance in Y is linear on either side of u == v.
    static std::optional<double> WaterContact(const VoxelWorld& world, Cell p,
            const double* o, const double* d, double from, double to) {
        const auto above = [&](double t) {
            const double u = (o[0]-p.x)+t*d[0], v = (o[2]-p.z)+t*d[2];
            return (o[1]-p.y)+t*d[1]-world.WaterHeight(p,u,v);
        };
        double a = above(from);
        if (a<=0) return from;
        double middle = to;
        if (d[0]!=d[2]) middle = std::clamp(((o[2]-p.z)-(o[0]-p.x))/(d[0]-d[2]),from,to);
        for (double end : {middle,to}) {
            if (end<=from) continue;
            const double b = above(end);
            if (b<=0) return from+(end-from)*a/(a-b);
            from = end;
            a = b;
        }
        return {};
    }

    template<class Sample>
    static std::optional<VoxelHit> TraceGrid(
        const Cell begin, const Cell end, Sample solid,
        const DirectX::SimpleMath::Vector3 &origin,
        const DirectX::SimpleMath::Vector3 &direction, Cell renderOrigin = {},
        float* fraction = nullptr, const VoxelWorld* world = nullptr) {
        const int lo[3] = {begin.x, begin.y, begin.z};
        const int hi[3] = {end.x, end.y, end.z};
        constexpr double inf = std::numeric_limits<double>::infinity();
        // Add the integral offset only after promotion. A large float would lose the half-cell.
        const double o[3] = {origin.x + 0.5 + renderOrigin.x, origin.y + 0.5 + renderOrigin.y,
                             origin.z + 0.5 + renderOrigin.z};
        const double d[3] = {direction.x, direction.y, direction.z};
        if (d[0] == 0 && d[1] == 0 && d[2] == 0) {
            return std::nullopt;
        }
        double enter = 0.0, leave = fraction ? std::nextafter(1.0,inf) : inf;
        for (int a = 0; a < 3; ++a) {
            if (d[a] == 0) {
                if (o[a] < lo[a] || o[a] >= hi[a])
                    return std::nullopt;
                continue;
            }
            const double t0 = (lo[a] - o[a]) / d[a];
            const double t1 = (hi[a] - o[a]) / d[a];
            enter = std::max(enter, std::min(t0, t1));
            leave = std::min(leave, std::max(t0, t1));
            if (enter >= leave)
                return std::nullopt;
        }

        int cell[3], step[3];
        double next[3], delta[3];
        for (int a = 0; a < 3; ++a) {
            const double p = o[a] + enter * d[a];
            const int index = d[a] < 0
                                  ? static_cast<int>(std::ceil(p)) - 1
                                  : static_cast<int>(std::floor(p));
            cell[a] = std::clamp(index, lo[a], hi[a] - 1);
            step[a] = (d[a] > 0) - (d[a] < 0);
            if (step[a] == 0) {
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
            const std::optional<bool> occupied = solid(current);
            if (!occupied) return std::nullopt;
            const double t = std::min({next[0], next[1], next[2]});
            if (*occupied) {
                std::optional<double> contact = enter;
                if (world && (!world->PartialWater().empty() || !world->Waterfalls().empty()) &&
                    world->GetBlock(current)==BlockType::Water &&
                    world->Chunks().at(Locate(current).chunk).Readable())
                    contact = WaterContact(*world,current,o,d,enter,std::min(t,leave));
                if (contact) {
                    if (fraction) *fraction = static_cast<float>(*contact);
                    return VoxelHit{current, previous};
                }
            }
            if (t >= leave)
                return std::nullopt;
            enter = t;

            int crossed = 0;
            const double tolerance = 1e-12 * std::max(1.0, std::abs(t));
            for (int a = 0; a < 3; ++a) {
                if (next[a] > t + tolerance)
                    continue;
                cell[a] += step[a];
                if (cell[a] < lo[a] || cell[a] >= hi[a])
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

    std::optional<MotionHit> TraceMotion(const VoxelWorld& world, Cell renderOrigin,
        const DirectX::SimpleMath::Vector3& start, const DirectX::SimpleMath::Vector3& delta) {
        MotionHit result{};
        const auto hit = TraceGrid(world.MinCell(),world.EndCell(),[&](Cell p) -> std::optional<bool> {
            const auto [c, local] = Locate(p);
            const auto& chunk = world.Chunks().at(c);
            if (!chunk.Readable()) {
                result.type = BlockType::Air; // Stop without spawning a splash.
                return true;
            }
            result.type = world.Waterfalls().empty() ? chunk.blocks.GetBlock(local.x,local.y,local.z) : world.GetBlock(p);
            return result.type != BlockType::Air;
        },start,delta,renderOrigin,&result.fraction,&world);
        if (!hit) return {};
        result.cell = hit->block;
        return result;
    }

    std::optional<VoxelHit> Raycast(const VoxelWorld &world,
                                    const DirectX::SimpleMath::Vector3 &origin,
                                    const DirectX::SimpleMath::Vector3 &direction,
                                    Cell renderOrigin, const WorldSettings* limits, WaterPick water) {
        auto lo = world.MinCell(), hi = world.EndCell();
        if (limits) {
            lo.y = std::max(lo.y, limits->minY);
            hi.y = std::min(hi.y, limits->maxY + 1);
            if (lo.y >= hi.y) return std::nullopt;
        }
        return TraceGrid(lo, hi, [&](Cell p) -> std::optional<bool> {
            const auto [c, local] = Locate(p);
            const auto& state = world.Chunks().at(c);
            if (!state.Readable()) return {}; // Never pick through a layer of unknown blocks.
            const auto type = world.Waterfalls().empty() ? state.blocks.GetBlock(local.x,local.y,local.z) : world.GetBlock(p);
            return Definition(type).pickable && !(water == WaterPick::Through && type == BlockType::Water);
        }, origin, direction, renderOrigin, nullptr, &world);
    }

    std::optional<VoxelHit> Raycast(
        const VoxelChunk &chunk,
        const DirectX::SimpleMath::Vector3 &origin,
        const DirectX::SimpleMath::Vector3 &direction) {
        constexpr int n = VoxelChunk::Size;
        return TraceGrid({0, 0, 0}, {n, n, n},
                         [&](Cell p) { return Definition(chunk.GetBlock(p.x, p.y, p.z)).pickable; },
                         origin, direction);
    }
}
