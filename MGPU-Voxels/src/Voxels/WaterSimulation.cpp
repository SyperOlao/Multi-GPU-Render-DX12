#include "TerrainStream.h"
#include <algorithm>
#include <array>
#include <unordered_map>

namespace Voxels {
    namespace {
        constexpr int Full = VoxelWorld::FullWater;
        constexpr std::size_t MaxCellsPerStep = 512;
        Cell Below(Cell p) { return {p.x,p.y-1,p.z}; }
        Cell Above(Cell p) { return {p.x,p.y+1,p.z}; }
        std::array<Cell,4> Sides(Cell p) {
            return {{{p.x-1,p.y,p.z},{p.x+1,p.y,p.z},{p.x,p.y,p.z-1},{p.x,p.y,p.z+1}}};
        }
    }

    void TerrainStream::ResetWater() {
        activeWater_.clear();
        queuedWater_.clear();
        waterTime_ = 0;
        waterTick_ = 0;
    }

    void TerrainStream::RestoreWater(VoxelWorld& world, ChunkCoord c) {
        RefreshDetail(world,c);
        if (config_.stage6) return;
        const auto& changes = Edits();
        if (changes.empty()) return;
        if (const auto it=changes.find(c); it!=changes.end()) {
            for (const auto& [index, edit] : it->second) {
                const auto p = GlobalCell(c,index);
                if (edit.waterLevel) world.SetFlow(p,edit.waterLevel);
                WakeWater(world,p);
            }
        }
        // Only a newly opened seam can restart a resting flow on the old side.
        // Do not walk the entire save history on every camera move.
        constexpr int n = VoxelChunk::Size;
        for (int stride : {1,n,n*n}) for (int d : {-1,1}) {
            const ChunkCoord neighbor{c.x+(stride==n*n ? d : 0),c.y+(stride==n ? d : 0),c.z+(stride==1 ? d : 0)};
            if (!world.Bounds().Contains(neighbor)) continue;
            const auto it=changes.find(neighbor);
            if (it==changes.end()) continue;
            for (const auto& [index,edit] : it->second)
                if (index/stride%n==(d>0 ? 0 : n-1)) WakeWater(world,GlobalCell(neighbor,index));
        }
    }

    void TerrainStream::WakeWater(const VoxelWorld& world, Cell p) {
        const auto wake = [&](Cell q) {
            if (world.BaseBlock(q)==BlockType::Water && queuedWater_.insert(q).second)
                activeWater_.push_back(q);
        };
        wake(p);
        wake(Above(p));
        wake(Below(p));
        for (Cell q : Sides(p)) wake(q);
    }

    bool TerrainStream::UpdateWater(VoxelWorld& world, double seconds, bool paused,
                                     std::vector<Cell>* changedCells) {
        if (config_.stage6 || !(seconds>0)) return false;
        waterTime_ = std::min(waterTime_+seconds,2*WaterStep);
        if (paused) return false;
        bool changed = false;
        while (!activeWater_.empty() && waterTime_ >= WaterStep) {
            waterTime_ -= WaterStep;
            changed |= TickWater(world,changedCells);
        }
        if (activeWater_.empty()) waterTime_ = 0;
        return changed;
    }

    bool TerrainStream::TickWater(VoxelWorld& world, std::vector<Cell>* changedCells) {
        // Use the starting volume for all fluxes. Incoming water cannot leave
        // again during this step, even when several streams meet at a corner.
        struct Volume {
            int initial = -1, available = -1, next = -1;
            int incoming = 0;
            unsigned visited = 0;
        };
        const auto count = std::min(activeWater_.size(),MaxCellsPerStep);
        std::unordered_map<Cell,Volume,CellHash> volumes;
        volumes.reserve(count*6);
        std::vector<Cell> sampled;
        sampled.reserve(count*6);
        const auto sample = [&](Cell p) -> Volume& {
            auto [it,inserted] = volumes.try_emplace(p);
            auto& v = it->second;
            if (!inserted) return v;
            const auto& w = config_.world;
            if (p.y < w.minY || p.y > w.maxY || (p.y==w.minY && w.HasCaves())) return v;
            const auto [c,local] = Locate(p);
            const auto chunk = world.Chunks().find(c);
            if (chunk==world.Chunks().end() || chunk->second.loading) return v;
            const auto type = chunk->second.blocks.GetBlock(local.x,local.y,local.z);
            if (type==BlockType::Air || type==BlockType::Water) {
                v.initial = v.available = v.next = type==BlockType::Air ? 0 : world.WaterLevel(p);
                sampled.push_back(p);
            }
            return v;
        };

        // Falling columns descend together. Reserve the lower transfer first
        // so the cell directly above can occupy the space just vacated.
        std::vector<Cell> active(activeWater_.begin(),activeWater_.begin()+count);
        activeWater_.erase(activeWater_.begin(),activeWater_.begin()+count);
        std::sort(active.begin(),active.end(),[](Cell a,Cell b) {
            return a.y==b.y ? a<b : a.y<b.y;
        });
        for (Cell p : active) {
            queuedWater_.erase(p);
            auto& src = sample(p);
            if (src.initial <= 0) continue;
            auto& down = sample(Below(p));
            if (down.next < 0) continue;
            const int fall = std::min(src.initial,Full-down.next);
            src.available -= fall;
            src.next -= fall;
            down.next += fall;
        }

        // Divide a height difference between all competing inlets/outlets.
        // A single breach in a lake must not spend four full half-cell fluxes.
        struct Flow { Volume* from; Volume* to; int difference, outlets, head; };
        std::vector<Flow> flows;
        flows.reserve(count*2);
        unsigned search = 0;
        int pressureBudget = 256;
        ++waterTick_;
        for (Cell p : active) {
            auto& src = sample(p);
            if (src.available<=0) continue;
            const auto sides = Sides(p);
            const auto start = flows.size();
            int walls = 0;
            for (unsigned i=0;i<4;++i) {
                const Cell q = sides[(i+waterTick_)%4];
                auto& side = sample(q);
                if (side.available<0) { ++walls; continue; }
                if (side.available>=src.available) continue;
                const int lower = sample(Below(q)).next;
                const bool spill = !side.available && lower>=0 && lower<Full;
                const int difference = src.available-side.available;
                if (difference<2 && !spill) continue;
                ++side.incoming;
                const int head = spill ? std::min(Full/4,difference) : 0;
                flows.push_back({&src,&side,difference+head,0,head});
            }
            for (auto i=start;i<flows.size();++i) flows[i].outlets = int(flows.size()-start);

            // Hydrostatic head in a confined channel. A full, submerged path
            // can displace an equal volume into a lower free surface (U-tube).
            // Search locally, never flood-fill a whole ocean or cross a wall.
            if (flows.size()!=start || !walls || pressureBudget<=0 ||
                sample(Below(p)).available!=Full || sample(Above(p)).initial>0) continue;
            std::array<Cell,48> path;
            unsigned read=0, end=0;
            ++search;
            const auto visit = [&](Cell q) {
                auto& v=sample(q);
                if (v.available!=Full || v.visited==search || end==path.size()) return;
                v.visited=search;
                path[end++]=q;
            };
            visit(Below(p));
            while (read<end && pressureBudget>0) {
                --pressureBudget;
                const auto q=path[read++];
                const auto top=Above(q);
                auto& outlet=sample(top);
                if (outlet.available>=0 && outlet.available<Full && !(top==p)) {
                    const int delta = (p.y-top.y)*Full + src.available-outlet.available;
                    if (delta>=2) {
                        ++outlet.incoming;
                        flows.push_back({&src,&outlet,std::min(delta,Full),1,(p.y-top.y)*Full});
                        break;
                    }
                }
                if (top.y<p.y) visit(top);
                visit(Below(q));
                for (auto lateral : Sides(q)) visit(lateral);
            }
        }

        for (const auto& f : flows) {
            auto& from=*f.from;
            auto& to=*f.to;
            const int share = std::max(1,f.difference/(1+std::max(f.outlets,to.incoming)));
            // Rounding several weak fluxes up to a unit can invert a slope
            // and keep a closed pool oscillating. Stop at equal head.
            const int limit=std::max(0,(from.next+f.head-to.next)/2);
            const int amount = std::min({share,from.available,Full-to.next,limit});
            from.available -= amount;
            from.next -= amount;
            to.next += amount;
        }
        bool changed = false;
        // Hash-table iteration order must not affect the next active set.
        std::set<ChunkCoord> affected;
        for (Cell p : sampled) {
            const auto& v = volumes.at(p);
            if (v.next == v.initial) continue;
            const auto type = v.next ? BlockType::Water : BlockType::Air;
            if (ApplyEdit(world,p,type,v.next,false)) {
                if (changedCells) changedCells->push_back(p);
                affected.insert(Locate(p).chunk);
                changed = true;
            }
        }
        for (const auto c : affected) RefreshDetail(world,c);
        return changed;
    }
}
