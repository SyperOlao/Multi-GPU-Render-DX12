#include "TerrainStream.h"
#include <algorithm>
#include <tuple>

namespace Voxels {
    ChunkWindow TerrainStream::Window(ChunkCoord camera, int padding) const {
        const int bottom = ChunkIndex(config_.world.minY), top = ChunkIndex(config_.world.maxY);
        const int y = std::clamp(camera.y, bottom, top);
        const int r = config_.view.radiusXZ + padding, v = config_.view.radiusY + padding;
        return {{camera.x-r, std::max(y-v, bottom), camera.z-r},
                {camera.x+r, std::min(y+v, top), camera.z+r}};
    }

    CellSample TerrainStream::Sample(const VoxelWorld& world, Cell p) const {
        if (p.y < config_.world.minY || p.y > config_.world.maxY)
            return {CellStatus::OutsideWorld, {}};
        const auto [c, local] = Locate(p);
        if (requests_.count(c)) return {CellStatus::Pending, {}};
        if (world.Bounds().Contains(c)) return {CellStatus::Ready, world.GetBlock(p)};
        const auto it = cache_.find(c);
        if (it != cache_.end())
            return {CellStatus::Ready, it->second.GetBlock(local.x, local.y, local.z)};
        return {CellStatus::Unloaded, {}};
    }

    const TerrainStream::Changes& TerrainStream::Edits() const {
        static const Changes empty;
        const auto it=edits_.find(config_.SaveKey());
        return it==edits_.end() ? empty : it->second;
    }

    void TerrainStream::RestoreEdits(const WorldConfig& config, Changes edits) {
        // Called before Attach/Open. The outgoing disk world has been flushed.
        config.Validate();
        ResetWater();
        edits_.clear();
        if (!edits.empty()) edits_.emplace(config.SaveKey(),std::move(edits));
        ++revision_;
    }

    void TerrainStream::UpdateView(const WorldConfig& config) {
        config.Validate();
        if (!(config.SaveKey()==config_.SaveKey())) throw std::logic_error("Different world");
        // Even when Y clipping leaves the active bounds unchanged, refresh the prefetch ring.
        if (!config.view.SameRadii(config_.view)) previous_.reset();
        config_=config;
        ++revision_;
    }

    void TerrainStream::Open(VoxelWorld& world, const WorldConfig& config) {
        config.Validate();
        if (!(config.SaveKey() == config_.SaveKey())) world.BeginWorld();
        config_ = config;
        ++revision_;
        Reload(world);
    }

    bool TerrainStream::Edit(VoxelWorld& world, Cell p, BlockType type) {
        return ApplyEdit(world,p,type,VoxelWorld::FullWater,true);
    }

    bool TerrainStream::ApplyEdit(VoxelWorld& world, Cell p, BlockType type, int level, bool manual) {
        if (config_.world.HasCaves() &&
            p.y == config_.world.minY && type == BlockType::Air) return false;
        const auto [c, local] = Locate(p);
        if (!world.Bounds().Contains(c) || p.y < config_.world.minY || p.y > config_.world.maxY ||
            static_cast<unsigned>(type) >= BlockCount) return false;
        const int index = CellIndex(local);
        const auto pending = requests_.find(c);
        auto& changes=edits_[config_.SaveKey()];
        std::optional<BlockType> original;
        if (pending == requests_.end()) {
            original=world.GetBlock(p);
            if (!(manual ? world.SetBlock(p,type,level) : world.SetFlow(p,level))) return false;
        } else {
            // Air on an unfilled placeholder is a real deletion. Save it before the
            // worker sees the base terrain, even when the placeholder already reads air.
            const auto& entries = changes[c];
            const auto prior = entries.find(index);
            if (prior != entries.end() && prior->second.type == type && !prior->second.waterLevel) return false;
            auto& request = pending->second;
            if (request.submitted) queue_.CancelQueued(c);
            else waiting_.erase(std::remove(waiting_.begin(), waiting_.end(), c), waiting_.end());
            ++request.ticket.revision;
            request.submitted = false;
            request.edit = p;
            waiting_.push_back(c);
        }
        auto& entries=changes[c];
        const auto prior=entries.find(index);
        if (prior!=entries.end()) original=prior->second.original;
        const auto partial = static_cast<std::uint8_t>(type==BlockType::Water && level<VoxelWorld::FullWater ? level : 0);
        if (original==type && !partial) {
            entries.erase(index);
            if (entries.empty()) changes.erase(c);
        } else entries[index]={type,original,!original,partial};
        ++revision_;
        if (manual) world.PrioritizeEdit(p);
        if (!config_.stage6 && pending == requests_.end()) WakeWater(world,p);
        return true;
    }

    void TerrainStream::Cancel(VoxelWorld& world) {
        world.KeepSideBorders(false);
        ResetWater();
        queue_.CancelQueued();
        for (const auto& [c, request] : requests_)
            if (world.Bounds().Contains(c)) world.SetLoading(c, false);
        activePending_ = 0;
        requests_.clear();
        waiting_.clear();
        cache_.clear();
        surfaces_.clear();
        previous_.reset();
    }

    void TerrainStream::RequestChunk(const VoxelWorld& world, ChunkCoord c) {
        requests_.emplace(c, Request{{c, world.WorldId(), ++generation_, 1}});
    }

    void TerrainStream::Reload(VoxelWorld& world) {
        Cancel(world);
        if (config_.stage6) ClearEdits();
        for (const auto& [c,state] : world.Chunks()) {
            RequestChunk(world,c);
            world.SetLoading(c,true);
            waiting_.push_back(c);
            ++activePending_;
        }
    }

    unsigned TerrainStream::Resize(VoxelWorld& world, ChunkWindow active, ChunkWindow outer) {
        // Reorder work that has not started yet. Keep running tickets only for
        // the intersection. Re-entering an evicted coordinate gets a fresh generation.
        for (const auto& ticket : queue_.CancelQueued()) {
            const auto it = requests_.find(ticket.coord);
            if (it != requests_.end() && it->second.ticket == ticket) it->second.submitted = false;
        }
        for (auto it = requests_.begin(); it != requests_.end();) {
            if (!outer.Contains(it->first)) it = requests_.erase(it);
            else ++it;
        }
        for (auto it = cache_.begin(); it != cache_.end();) {
            if (!outer.Contains(it->first)) it = cache_.erase(it);
            else ++it;
        }
        for (auto it = surfaces_.begin(); it != surfaces_.end();) {
            const auto [x,z] = it->first;
            if (!outer.Contains({x,outer.first.y,z})) it = surfaces_.erase(it);
            else ++it;
        }
        for (const auto& [c,state] : world.Chunks())
            if (!state.loading && !active.Contains(c) && outer.Contains(c)) cache_.emplace(c, state.blocks);

        unsigned misses = 0;
        const auto before=world.Bounds();
        if (!active.Contains(before.first) || !active.Contains(before.last)) ++evictions_;
        for (const auto c : world.Resize(active.first, active.last)) {
            auto cached = cache_.extract(c);
            if (!cached.empty()) {
                world.Replace(c, std::move(cached.mapped()));
                RestoreWater(world,c);
            }
            else if (!requests_.count(c)) {
                RequestChunk(world,c);
                ++misses;
            }
        }
        for (int x = outer.first.x; x <= outer.last.x; ++x)
            for (int y = outer.first.y; y <= outer.last.y; ++y)
                for (int z = outer.first.z; z <= outer.last.z; ++z) {
                    const ChunkCoord c{x,y,z};
                    if (!active.Contains(c) && !cache_.count(c) && !requests_.count(c)) RequestChunk(world,c);
                }

        waiting_.clear();
        activePending_ = 0;
        for (const auto& [c,request] : requests_) {
            if (active.Contains(c)) {
                world.SetLoading(c,true);
                ++activePending_;
            }
            if (!request.submitted) waiting_.push_back(c);
        }
        return misses;
    }

    void TerrainStream::Move(VoxelWorld& world, ChunkCoord first, ChunkCoord last) {
        previous_.reset();
        Resize(world, {first,last}, {first,last});
    }

    unsigned TerrainStream::Follow(VoxelWorld& world, ChunkCoord camera,
                                   const std::function<bool(ChunkCoord)>& visible) {
        camera.y = std::clamp(camera.y, ChunkIndex(config_.world.minY), ChunkIndex(config_.world.maxY));
        const auto active = Window(camera);
        if (previous_ && *previous_ == camera && world.Bounds() == active) return 0;
        const auto outer = Window(camera, config_.stage6 ? 0 : 1);
        const auto misses = Resize(world, active, outer);
        const auto last = previous_.value_or(camera);
        previous_ = camera;
        const auto priority = [&](ChunkCoord c) {
            const int dx = c.x-camera.x, dy = c.y-camera.y, dz = c.z-camera.z;
            const int distance = dx*dx + dy*dy + dz*dz;
            const auto ahead = std::int64_t(dx)*(camera.x-last.x) + std::int64_t(dy)*(camera.y-last.y)
                             + std::int64_t(dz)*(camera.z-last.z);
            return std::make_tuple(std::min(distance, 2), visible && !visible(c), ahead <= 0, distance, -ahead, c);
        };
        // Test the frustum once per candidate, not on every sort comparison.
        const int rows = outer.last.y - outer.first.y + 1;
        const int side = outer.last.x - outer.first.x + 1;
        std::vector<decltype(priority(camera))> keys(side * rows * side);
        const auto index = [&](ChunkCoord c) {
            return ((c.x-outer.first.x)*rows + c.y-outer.first.y)*side + c.z-outer.first.z;
        };
        for (const auto& [c,state] : world.Chunks())
            if (state.dirty || state.loading) keys[index(c)] = priority(c);
        // Cache both flags alongside the spatial keys to avoid probing the map
        // on every comparison when sorting large windows.
        std::vector<std::pair<bool, bool>> loadOrder(keys.size());
        for (const auto& [c,request] : requests_) {
            if (request.submitted) continue;
            const bool background = !active.Contains(c);
            loadOrder[index(c)] = {background, !request.edit.has_value()};
            if (background) keys[index(c)] = priority(c);
        }
        const auto before = [&](ChunkCoord a, ChunkCoord b) { return keys[index(a)] < keys[index(b)]; };
        world.Prioritize(before);
        std::sort(waiting_.rbegin(), waiting_.rend(), [&](ChunkCoord a, ChunkCoord b) {
            const auto& left = loadOrder[index(a)];
            const auto& right = loadOrder[index(b)];
            if (left != right) return left < right;
            return before(a,b);
        });
        return misses;
    }

    std::shared_ptr<const SurfaceTile> TerrainStream::Columns(ChunkCoord c) const {
        const auto it = surfaces_.find({c.x,c.z});
        return it == surfaces_.end() ? nullptr : it->second;
    }

    std::vector<Cell> TerrainStream::ObstaclesAbove(ChunkWindow active) const {
        std::vector<Cell> result;
        const auto saved = edits_.find(config_.SaveKey());
        if (saved == edits_.end()) return result;
        constexpr int n = VoxelChunk::Size;
        for (const auto& [c,entries] : saved->second) {
            if (c.y <= active.last.y || !active.Contains({c.x,active.last.y,c.z})) continue;
            const auto base = FirstCell(c);
            for (const auto& [index,change] : entries)
                if (change.type != BlockType::Air)
                    result.push_back({base.x + index/(n*n),base.y + index/n%n,base.z + index%n});
        }
        return result;
    }

    GenerationQueue::Job TerrainStream::Snapshot(const Request& request) const {
        GenerationQueue::Job job{request.ticket, config_.world};
        job.surface = Columns(request.ticket.coord);
        const auto saved = edits_.find(config_.SaveKey());
        if (saved != edits_.end()) {
            const auto changes = saved->second.find(request.ticket.coord);
            if (changes != saved->second.end()) {
                job.edits.reserve(changes->second.size());
                for (const auto& [index,change] : changes->second)
                    job.edits.push_back({static_cast<std::uint16_t>(index),change.type});
            }
        }
        return job;
    }

    TerrainStream::Stats TerrainStream::Pump(VoxelWorld& world, bool uploadsFull, bool prefetch) {
        Stats stats;
        using Clock = std::chrono::steady_clock;
        const auto deadline = Clock::now() + ApplyBudget;
        while (stats.applied + stats.stale < ResultsPerFrame && Clock::now() < deadline) {
            auto result = queue_.Pop();
            if (!result) break;
            const auto c = result->ticket.coord;
            const auto it = requests_.find(c);
            if (it == requests_.end() || !(it->second.ticket == result->ticket) ||
                result->ticket.world != world.WorldId()) {
                ++stats.stale;
                continue;
            }
            if (result->error) std::rethrow_exception(result->error);
            if (!result->originals.empty()) {
                auto& chunks=edits_.at(config_.SaveKey());
                auto& entries=chunks.at(c);
                for (auto [index,base] : result->originals) {
                    auto& edit=entries.at(index);
                    if (edit.type==base && !edit.waterLevel) entries.erase(index);
                    else {
                        edit.original=base;
                        edit.pending=false;
                    }
                }
                if (entries.empty()) chunks.erase(c);
            }
            // Share the first valid tile across vertical layers. Cancelled jobs cannot seed this cache.
            surfaces_.try_emplace(std::make_pair(c.x,c.z), std::move(result->surface));
            if (world.Bounds().Contains(c)) {
                world.Replace(c, std::move(result->blocks));
                world.SetLoading(c,false);
                RestoreWater(world,c);
                if (it->second.edit) world.PrioritizeEdit(*it->second.edit);
                --activePending_;
            } else {
                cache_.emplace(c, std::move(result->blocks));
            }
            requests_.erase(it);
            ++stats.applied;
        }

        // Even under upload pressure, collect completed work to make room for the next window.
        while (!uploadsFull && !waiting_.empty() && !queue_.Full() && stats.started < StartsPerFrame) {
            const auto c = waiting_.back();
            const bool background = !world.Bounds().Contains(c);
            if (background && (!prefetch || stats.prefetched >= PrefetchPerFrame)) break;
            auto& request = requests_.at(c);
            queue_.Submit(Snapshot(request), request.edit.has_value());
            request.submitted = true;
            waiting_.pop_back();
            ++stats.started;
            if (background) ++stats.prefetched;
        }
        return stats;
    }
}
