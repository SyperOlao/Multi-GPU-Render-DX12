#include "TerrainStream.h"
#include "Rendering/GpuGenerator.h"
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
        if (const auto it=requests_.find(c); it!=requests_.end() && !it->second.refreshing)
            return {CellStatus::Pending, {}};
        if (world.Bounds().Contains(c)) return {CellStatus::Ready, world.GetBlock(p)};
        const auto it = cache_.find(c);
        if (it != cache_.end())
            return {CellStatus::Ready, it->second.blocks.GetBlock(local.x, local.y, local.z)};
        return {CellStatus::Unloaded, {}};
    }

    const TerrainStream::Changes& TerrainStream::Edits() const {
        static const Changes empty;
        const auto it=edits_.find(config_.SaveKey());
        return it==edits_.end() ? empty : it->second;
    }

    void TerrainStream::CountEdits() {
        editCells_=editChunks_=0;
        for (const auto& [key,changes] : edits_) {
            editChunks_+=changes.size();
            for (const auto& [c,entries] : changes) editCells_+=entries.size();
        }
    }

    StreamMemory TerrainStream::ProtectedMemory() const {
        // Keep the delta log even after eviction. Include the writer snapshot,
        // per-cell water level, queue and container overhead.
        return {editChunks_*320 + editCells_*224 + activeWater_.size()*96,0};
    }

    void TerrainStream::RestoreEdits(const WorldConfig& config, Changes edits) {
        // Called before Attach/Open. The outgoing disk world has been flushed.
        config.Validate();
        ResetWater();
        edits_.clear();
        if (!edits.empty()) edits_.emplace(config.SaveKey(),std::move(edits));
        CountEdits();
        ++revision_;
    }

    void TerrainStream::UpdateView(const WorldConfig& config) {
        config.Validate();
        if (!(config.SaveKey()==config_.SaveKey())) throw std::logic_error("Different world");
        // Even when Y clipping leaves the active bounds unchanged, refresh the prefetch ring.
        if (!config.view.SameRadii(config_.view) || config.view.lod!=config_.view.lod) previous_.reset();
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
            original=world.BaseBlock(p);
            if (!(manual ? world.SetBlock(p,type,level) : world.SetFlow(p,level))) return false;
        } else {
            // Air on an unfilled placeholder is a real deletion. Save it before the
            // worker sees the base terrain, even when the placeholder already reads air.
            if (pending->second.refreshing) {
                original=world.BaseBlock(p);
                if (!world.SetBlock(p,type,level)) return false;
            }
            const auto& entries = changes[c];
            const auto prior = entries.find(index);
            if (!pending->second.refreshing && prior != entries.end() &&
                prior->second.type == type && !prior->second.waterLevel) return false;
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
            editCells_-=entries.erase(index);
            if (entries.empty()) { changes.erase(c); --editChunks_; }
        } else {
            if (entries.empty()) ++editChunks_;
            if (prior==entries.end()) ++editCells_;
            entries[index]={type,original,!original,partial};
        }
        ++revision_;
        if (manual && pending==requests_.end()) RefreshDetail(world,c);
        if (manual) world.PrioritizeEdit(p);
        if (!config_.stage6 && pending == requests_.end()) WakeWater(world,p);
        return true;
    }

    void TerrainStream::RefreshDetail(VoxelWorld& world, ChunkCoord c) const {
        const auto& edits=Edits();
        std::uint64_t mask=0;
        if (const auto it=edits.find(c);it!=edits.end())
            for (const auto& [index,entry] : it->second) mask |= ChunkLod::DetailBit(index);
        world.SetDetailMask(c,mask);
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

    unsigned TerrainStream::GpuJobs() const { return gpu_ ? gpu_->Outstanding() : 0; }

    bool TerrainStream::SetGpuGeneration(VoxelWorld& world, bool enabled, bool refresh) {
        if (enabled && !gpu_) return false;
        if (enabled==useGpu_) return true;
        useGpu_=enabled;
        if (!refresh) return true;

        // Change only the execution backend. Keep the save, simulation, DDA
        // and old render slots live until the replacement tickets complete.
        queue_.CancelQueued();
        cache_.clear();
        waiting_.clear();
        previous_.reset();
        for (auto& [c,request] : requests_) {
            ++request.ticket.revision;
            request.submitted=false;
        }
        for (const auto& [c,state] : world.Chunks()) {
            if (requests_.count(c)) continue;
            RequestChunk(world,c);
            requests_.at(c).refreshing=true;
            world.SetLoading(c,true,true);
            ++activePending_;
        }
        for (const auto& [c,request] : requests_) waiting_.push_back(c);
        world.MarkAllDirty();
        return true;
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
            else {
                if (!active.Contains(it->first)) it->second.refreshing=false;
                ++it;
            }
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
            if (!state.loading && !active.Contains(c) && outer.Contains(c)) cache_.emplace(c, CachedChunk{state.blocks,state.generated});

        unsigned misses = 0;
        const auto before=world.Bounds();
        if (!active.Contains(before.first) || !active.Contains(before.last)) ++evictions_;
        for (const auto c : world.Resize(active.first, active.last)) {
            auto cached = cache_.extract(c);
            if (!cached.empty()) {
                world.Replace(c, std::move(cached.mapped().blocks), std::move(cached.mapped().generated));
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
                world.SetLoading(c,true,request.refreshing);
                ++activePending_;
            }
            if (!request.submitted) waiting_.push_back(c);
        }
        return misses;
    }

    void TerrainStream::Move(VoxelWorld& world, ChunkCoord first, ChunkCoord last) {
        previous_.reset();
        Resize(world, {first,last}, {first,last});
        world.SelectLods({},0,config_.world.minY,config_.world.maxY);
    }

    unsigned TerrainStream::Follow(VoxelWorld& world, ChunkCoord camera,
                                   const std::function<bool(ChunkCoord)>& visible, StreamMemory live) {
        camera.y = std::clamp(camera.y, ChunkIndex(config_.world.minY), ChunkIndex(config_.world.maxY));
        auto active=Window(camera);
        auto outer=Window(camera,1);
        auto budget=budget_;
        if (config_.stage6) budget.prefetch=false;
        budget.gpuGeneration=useGpu_;
        plannedEdits_=StreamBudget::Aligned(ProtectedMemory().ram);
        // Upload/readback pairs, scratch, free slices and generation/mesh
        // tickets can stay alive across a switch back to CPU generation.
        StreamMemory protectedData{plannedEdits_,0};
        if (gpu_) protectedData=protectedData+StreamMemory{
            2*GenerationQueue::MaxJobs*StreamBudget::Page,
            (1+GpuGenerator::SpareSlices+2*GenerationQueue::MaxJobs)*StreamBudget::Page};
        const auto next=budget.Fit(config_.view,active.last.y-active.first.y+1,
                                   outer.last.y-outer.first.y+1,protectedData,live);
        active.first.x=camera.x-next.radius;
        active.first.z=camera.z-next.radius;
        active.last.x=camera.x+next.radius;
        active.last.z=camera.z+next.radius;
        const bool sameRing=plan_.prefetch==next.prefetch;
        plan_=next;
        if (previous_ && *previous_ == camera && world.Bounds() == active && sameRing) return 0;
        if (plan_.prefetch) {
            outer.first.x=active.first.x-1;
            outer.first.z=active.first.z-1;
            outer.last.x=active.last.x+1;
            outer.last.z=active.last.z+1;
        } else outer=active;
        const auto misses = Resize(world, active, outer);
        world.SelectLods(camera,config_.stage6 ? 0 : config_.view.MaxLod(),config_.world.minY,config_.world.maxY);
        const auto last = previous_.value_or(camera);
        previous_ = camera;
        const auto priority = [&](ChunkCoord c, bool lodOnly=false) {
            const int dx = c.x-camera.x, dy = c.y-camera.y, dz = c.z-camera.z;
            const int distance = dx*dx + dy*dy + dz*dz;
            const auto ahead = std::int64_t(dx)*(camera.x-last.x) + std::int64_t(dy)*(camera.y-last.y)
                             + std::int64_t(dz)*(camera.z-last.z);
            return std::make_tuple(std::min(distance, 2), visible && !visible(c), lodOnly, ahead <= 0, distance, -ahead, c);
        };
        // Test the frustum once per candidate, not on every sort comparison.
        const int rows = outer.last.y - outer.first.y + 1;
        const int side = outer.last.x - outer.first.x + 1;
        std::vector<decltype(priority(camera))> keys(side * rows * side);
        const auto index = [&](ChunkCoord c) {
            return ((c.x-outer.first.x)*rows + c.y-outer.first.y)*side + c.z-outer.first.z;
        };
        for (const auto& [c,state] : world.Chunks())
            if (state.dirty || state.loading)
                // Fill newly visible strips before simplifying already visible meshes.
                keys[index(c)] = priority(c,state.dirty && state.lodOnly && state.lod.level);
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
        job.gpu = useGpu_;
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

    TerrainStream::Stats TerrainStream::Pump(VoxelWorld& world, bool uploadsFull, bool prefetch,
                                             Profiling::GenerationProbe* probe) {
        Stats stats;
        using Clock = std::chrono::steady_clock;
        const auto deadline = Clock::now() + ApplyBudget;
        while (stats.applied + stats.stale < ResultsPerFrame && Clock::now() < deadline) {
            auto result = gpu_ ? gpu_->Pop() : std::optional<GenerationQueue::Result>{};
            if (!result) result = queue_.Pop();
            if (!result) break;
            const auto c = result->ticket.coord;
            const auto it = requests_.find(c);
            if (it == requests_.end() || !(it->second.ticket == result->ticket) ||
                result->ticket.world != world.WorldId()) {
                ++stats.stale;
                continue;
            }
            if (result->error) std::rethrow_exception(result->error);
            if (result->preparedForGpu) {
                gpu_->Record(std::move(*result), probe);
                continue;
            }
            stats.prepareMs += result->prepareMs;
            stats.generateMs += result->generateMs;
            stats.editMs += result->editMs;
            stats.transferMs += result->transferMs;
            stats.readbackBytes += result->readbackBytes;
            if (!result->originals.empty()) {
                auto& chunks=edits_.at(config_.SaveKey());
                auto& entries=chunks.at(c);
                for (auto [index,base] : result->originals) {
                    auto& edit=entries.at(index);
                    if (edit.type==base && !edit.waterLevel) {
                        entries.erase(index);
                        --editCells_;
                    }
                    else {
                        edit.original=base;
                        edit.pending=false;
                    }
                }
                if (entries.empty()) { chunks.erase(c); --editChunks_; }
            }
            // Share the first valid tile across vertical layers. Cancelled jobs cannot seed this cache.
            surfaces_.try_emplace(std::make_pair(c.x,c.z), std::move(result->surface));
            if (world.Bounds().Contains(c)) {
                world.Replace(c, std::move(result->blocks), std::move(result->generated));
                world.SetLoading(c,false);
                RestoreWater(world,c);
                if (it->second.edit) world.PrioritizeEdit(*it->second.edit);
                --activePending_;
            } else {
                cache_.emplace(c, CachedChunk{std::move(result->blocks),std::move(result->generated)});
            }
            requests_.erase(it);
            ++stats.applied;
        }

        if (gpu_) gpu_->Submit(probe);

        // Even under upload pressure, collect completed work to make room for the next window.
        while (!waiting_.empty() && !queue_.Full(GpuJobs()) && stats.started < StartsPerFrame) {
            const auto c = waiting_.back();
            const bool background = !world.Bounds().Contains(c);
            if (background && (!prefetch || stats.prefetched >= PrefetchPerFrame)) break;
            if (uploadsFull) {
                stats.paused = true;
                break;
            }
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
