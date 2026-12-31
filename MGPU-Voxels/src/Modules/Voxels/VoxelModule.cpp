//
// Created by SyperOlao on 15.12.2026.
//

#include "VoxelModule.h"
#include "Controllers/Camera/VoxelCameraController.h"
#include "Scene/Scene.h"
#include "Rendering/ChunkVisibility.h"
#include "Rendering/GpuGenerator.h"
#include "Rendering/WaterSurface.h"
#include "Assets/VoxelAssets.h"
#include <cmath>
#include "Transform.h"
#include <random>
#include <chrono>
#include <stdexcept>
#include "Voxels/VoxelTerrain.h"
#include "Voxels/TerrainFeatures.h"

#include "Voxels/VoxelRaycast.h"

namespace Common {
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;

    VoxelModule::VoxelModule(const MeshingMode mode, int radius, const Voxels::WorldConfig& config)
        : radius_(radius), terrain_(config), world_({-radius, 0, -radius}, {radius-1, 0, radius-1}), mode_(mode) {
        weather_.Configure(config.weather);
    }

    void VoxelModule::SetLimits(Voxels::StreamMemory limits) {
        terrain_.SetBudget({limits,gpuMeshing_});
        pressure_=false;
        cooling_=0;
        if (streaming_) syncNeeded_=true;
    }

    Voxels::StreamMemory VoxelModule::Usage(const VoxelAssets& assets) const {
        // Sorted CPU instances, shaped rectangles, three upload slots and CPU mirrors.
        return terrain_.Plan().reserve+assets.MeshUsage()+Voxels::StreamMemory{waterFaces_*224,0};
    }

    std::size_t VoxelModule::MeshReserve() const {
        // Reuse the outgoing strip and its remeshed seam on the next crossing.
        // No preallocation. MeshUsage counts these pages towards the VRAM limit.
        constexpr std::size_t batch=GpuBuildsPerFrame*PEPEngine::Utils::globalCountFrameResources;
        if (!streaming_ || !gpuMeshing_ || terrain_.Config().stage6) return batch;
        const auto bounds=world_.Bounds();
        const std::size_t side=std::max(bounds.last.x-bounds.first.x,bounds.last.z-bounds.first.z)+1;
        const std::size_t layers=bounds.last.y-bounds.first.y+1;
        return std::min<std::size_t>(128,batch+2*side*layers);
    }

    bool VoxelModule::CanStage(VoxelAssets& assets, Voxels::StreamMemory cost) {
        if (!streaming_ || terrain_.Config().stage6) return true;
        const auto fits=[&] { return (Usage(assets)+cost).Fits(terrain_.Budget().limit); };
        if (fits()) return true;
        assets.ReclaimMeshes(0);
        if (fits()) return true;
        pressure_=true;
        return false;
    }

    void VoxelModule::UpdateBudget(VoxelAssets& assets) {
        if (++reclaimTick_%16==0) assets.ReclaimMeshes(MeshReserve());
        if (!streaming_ || terrain_.Config().stage6) return;
        if (cooling_) { --cooling_; return; }
        if (!pressure_ && Usage(assets).Fits(terrain_.Budget().limit)) return;
        assets.ReclaimMeshes(0);
        if (!pressure_ && Usage(assets).Fits(terrain_.Budget().limit)) return;
        pressure_=false;
        auto budget=terrain_.Budget();
        const auto& plan=terrain_.Plan();
        if (plan.prefetch) budget.prefetch=false;
        else if (plan.radius>0) {
            budget.prefetch=false;
            budget.radiusCap=plan.radius-1;
        } else return;
        // Resize cancels queued generation. Submitted frames still own their
        // old models, so allow retirement before contracting another ring.
        terrain_.SetBudget(budget);
        syncNeeded_=true;
        cooling_=4;
    }

    void VoxelModule::BeginMetrics(Profiling::FrameMetrics* metrics, Profiling::GenerationProbe* probe) {
        generationProbe_ = probe;
        if ((metrics != nullptr) != (metrics_ != nullptr) || (metrics && metrics->restartWorkers))
            scheduler_.TrackWorkers(metrics != nullptr);
        metrics_ = metrics;
        world_.TrackDirtyTime(metrics != nullptr);
    }

    void VoxelModule::SampleQueues(const VoxelAssets& assets) {
        if (!metrics_) return;
        metrics_->greedy = mode_ == MeshingMode::Greedy;
        metrics_->resident = static_cast<unsigned>(world_.Chunks().size());
        metrics_->dirtyAfter = static_cast<unsigned>(world_.DirtyCount());
        metrics_->streaming = streaming_;
        metrics_->gpuMeshing = gpuMeshing_;
        metrics_->gpuGeneration = terrain_.GpuGeneration();
        metrics_->workers = scheduler_.SampleWorkers();
        if (streaming_ && !terrain_.Config().stage6) {
            metrics_->lod=world_.LodCounts();
            metrics_->activeRadius=terrain_.Plan().radius;
            metrics_->prefetch=terrain_.Plan().prefetch;
            const auto used=Usage(assets), limit=terrain_.Budget().limit;
            metrics_->terrainRam=used.ram;
            metrics_->terrainVram=used.vram;
            metrics_->ramLimit=limit.ram;
            metrics_->vramLimit=limit.vram;
        }
    }

    void VoxelModule::Attach(Scene &, VoxelAssets &) {
        Fill(ChunkPattern::Terrain);
        world_.MarkAllDirty();
    }

    MeshId VoxelModule::StageMesh(VoxelAssets& assets, Voxels::ChunkCoord c) {
        auto& next = staged_[c];
        if (next.mesh) assets.RemoveMesh(next.mesh);
        next = {assets.CreateMeshSlot(),world_.Version(c)};
        return next.mesh;
    }

    void VoxelModule::UpdateShadows(Scene& scene) const {
        if (terrain_.Config().stage6 && !streaming_)
            scene.SetShadowBounds({RelativePosition({}, origin_), 175.f});
        else
            scene.SetShadowBounds(WindowShadow(shownLo_, shownHi_, origin_));
    }

    void VoxelModule::RetireChunks(Scene& scene, VoxelAssets& assets) {
        const auto bounds = world_.Bounds();
        const bool fade = streaming_ && !terrain_.Config().stage6 && !resetScene_ &&
                          terrain_.Plan().prefetch;
        for (auto it=renderData_.begin(); it!=renderData_.end();) {
            const auto c = it->first;
            auto& item = it->second;
            if (!resetScene_ && bounds.Contains(c)) { ++it; continue; }
            // Keep at most one outgoing ring. A teleport or a different world
            // must never leave stale objects over the new terrain.
            const auto withinRing = [](int v,int lo,int hi) { return v>=lo-1 && v<=hi+1; };
            if (fade && item.entity && withinRing(c.x,bounds.first.x,bounds.last.x) &&
                withinRing(c.y,bounds.first.y,bounds.last.y) && withinRing(c.z,bounds.first.z,bounds.last.z)) {
                fading_.insert(c);
                ++it;
                continue;
            }
            if (item.entity) scene.RemoveObject(item.entity);
            assets.RemoveMesh(item.mesh);
            waterFaces_-=item.waterFaces;
            fading_.erase(c);
            it=renderData_.erase(it);
        }
        for (auto it=dynamicWater_.begin();it!=dynamicWater_.end();) {
            if (resetScene_ || !bounds.Contains(*it)) it=dynamicWater_.erase(it);
            else ++it;
        }
        if (resetScene_) world_.MarkAllDirty();
        resetScene_=false;
        shownLo_=world_.MinCell();
        shownHi_=world_.EndCell();
        if (pattern_==ChunkPattern::Terrain) {
            shownLo_.y=std::max(shownLo_.y,terrain_.Config().world.minY);
            shownHi_.y=std::min(shownHi_.y,terrain_.Config().world.maxY+1);
        }
        UpdateShadows(scene);
    }

    void VoxelModule::PublishChunk(Scene& scene, VoxelAssets& assets, Voxels::ChunkCoord c,
                                   ChunkRenderData& item) {
        const auto version=assets.ResolveMesh(item.mesh);
        const auto& ranges=version.ranges;
        RenderableDesc desc{item.mesh,assets.MaterialIndex(BuiltinMaterial::Seamless)};
        if (HasBiomeMaps()) desc.surface=terrain_.Columns(c);
        if (dynamicWater_.count(c)) {
            // Solid mesh tickets deliberately survive flow. The water prefix of
            // an older CPU or GPU mesh can therefore be empty or out of date.
            // A solid mesh can arrive several frames after we published the
            // water for the very same edit. Keep its immutable instances.
            const auto revision=world_.Revision(c);
            if (!item.water || item.waterRevision!=revision) {
                item.water=std::make_shared<std::vector<Voxels::WaterFace>>(
                    Voxels::ShapeWater(world_,c,Voxels::VoxelMesher::BuildWater(world_,c)));
                item.waterRevision=revision;
            }
            desc.shapedWater=item.water;
        } else if (ranges && !ranges->water.empty() && !world_.PartialWater().empty()) {
            desc.shapedWater=std::make_shared<std::vector<Voxels::WaterFace>>(
                Voxels::ShapeWater(world_,c,ranges->water));
        }
        waterFaces_-=item.waterFaces;
        item.waterFaces=desc.shapedWater ? desc.shapedWater->size() : ranges ? ranges->water.size() : 0;
        waterFaces_+=item.waterFaces;
        const bool water=item.waterFaces!=0;
        if (!version.model && !version.indirect && !water) {
            if (item.entity) scene.RemoveObject(item.entity);
            item.entity=0;
            fading_.erase(c);
            return;
        }
        if (!item.entity) {
            if (!fading_.count(c)) item.visibility=1.f;
            auto object=MakeSceneObject(ObjectKind::Chunk);
            object->GetTransform()->SetPosition(RelativePosition(Voxels::FirstCell(c),origin_));
            item.entity=scene.AddObject(std::move(object));
        }
        desc.visibility=item.visibility;
        scene.SetRenderable(item.entity,std::move(desc));
    }

    void VoxelModule::SyncObjects(Scene& scene, VoxelAssets& assets, float dt) {
        const bool progressive=streaming_ && !terrain_.Config().stage6;
        const bool settled=!terrain_.ActivePending() && !world_.DirtyCount() && scheduler_.Idle() && assets.Idle();
        std::set<Voxels::ChunkCoord> refresh;
        if (pattern_==ChunkPattern::Terrain && !terrain_.ActivePending() && (weatherRefresh_ || !changes_.empty())) {
            if (weatherRefresh_) weather_.Publish(world_,terrain_,{},streaming_,&changes_);
            else weather_.Publish(world_,terrain_,changes_,streaming_,&changes_);
            weatherRefresh_=false;
        }
        // A drop can also change the shared top corners in a diagonal chunk
        // and the top of a column one layer below.
        // Many nearby cells can share a single chunk. Deduplicate before
        // consulting the render, visibility and mesh maps.
        std::set<Voxels::ChunkCoord> waterChunks;
        const auto bounds=world_.Bounds();
        const auto touch=[&](Voxels::ChunkCoord c) {
            if (bounds.Contains(c)) waterChunks.insert(c);
        };
        for (const auto p : changes_) {
            const auto lo=Voxels::Locate({p.x-1,p.y-1,p.z-1}).chunk;
            const auto hi=Voxels::Locate({p.x+1,p.y,p.z+1}).chunk;
            for (int x=lo.x;x<=hi.x;++x) for (int z=lo.z;z<=hi.z;++z)
                for (int y=lo.y;y<=hi.y;++y) touch({x,y,z});
            // Only the directly adjacent bottom face depends on a cell below.
            if (Voxels::ChunkIndex(p.y+1)!=hi.y)
                touch({Voxels::ChunkIndex(p.x),hi.y+1,Voxels::ChunkIndex(p.z)});
        }
        for (auto c : waterChunks) {
            dynamicWater_.insert(c);
            if (auto it=renderData_.find(c);it!=renderData_.end()) {
                it->second.water.reset();
                refresh.insert(c);
            }
        }
        std::set<Voxels::ChunkCoord> ready;
        for (auto it=staged_.begin();it!=staged_.end();) {
            const auto c=it->first;
            const auto& pending=it->second;
            if (!(world_.Version(c)==pending.ticket)) {
                assets.RemoveMesh(pending.mesh);
                it=staged_.erase(it);
                continue;
            }
            if ((progressive || settled) && assets.MeshReady(pending.mesh) && world_.EdgesReady(c))
                ready.insert(c);
            ++it;
        }
        const auto level=[&](Voxels::ChunkCoord c) { return world_.Chunks().at(c).lod.level; };
        if (progressive) Voxels::ChunkLod::FilterReady(ready,level,[&](Voxels::ChunkCoord c) {
            const auto it=renderData_.find(c);
            return it==renderData_.end() || it->second.lod<0 || !world_.Bounds().Contains(c)
                ? 1 : it->second.lod;
        });
        for (auto c : ready) {
            auto& item=renderData_[c];
            if (item.mesh) assets.RemoveMesh(item.mesh);
            else if (progressive) {
                item.visibility=0.f;
                fading_.insert(c);
            }
            item.mesh=staged_.at(c).mesh;
            // Uniform and fully opaque chunks have the same surface at every scale.
            item.lod=Voxels::ChunkLod::Invariant(world_.Chunks().at(c).blocks) ? -1 : level(c);
            staged_.erase(c);
            refresh.insert(c);
        }
        for (const auto c : refresh) PublishChunk(scene,assets,c,renderData_.at(c));
        publishing_=!settled || !staged_.empty();

        changes_.clear();
        const float step=std::clamp(dt,0.f,.05f)/.22f;
        for (auto it=fading_.begin();it!=fading_.end();) {
            const auto c=*it;
            auto& item=renderData_.at(c);
            const bool inside=world_.Bounds().Contains(c);
            item.visibility=std::clamp(item.visibility+(inside ? step : -step),0.f,1.f);
            if (!inside && item.visibility<=0) {
                scene.RemoveObject(item.entity);
                assets.RemoveMesh(item.mesh);
                waterFaces_-=item.waterFaces;
                renderData_.erase(c);
            } else {
                scene.SetVisibility(item.entity,item.visibility);
                if (!inside || item.visibility<1.f) { ++it; continue; }
            }
            it=fading_.erase(it);
        }
    }

    void VoxelModule::SetBlock(const int x, const int y, const int z, const bool solid) {
        Edit({x, y, z}, solid ? Voxels::BlockType::Grass : Voxels::BlockType::Air);
    }

    void VoxelModule::Edit(Voxels::Cell cell, Voxels::BlockType type) {
        if (pattern_ == ChunkPattern::Terrain) {
            if (terrain_.Edit(world_, cell, type)) {
                changes_.push_back(cell);
                publishing_ = true;
            }
        }
        else if (world_.SetBlock(cell, type)) world_.PrioritizeEdit(cell);
    }

    void VoxelModule::OpenWorld(const Voxels::WorldConfig& config) {
        config.Validate();
        const auto& old = terrain_.Config();
        const bool same = config.SaveKey()==old.SaveKey() && pattern_ == ChunkPattern::Terrain;
        weather_.Configure(config.weather);
        if (same) {
            // Follow resizes the window incrementally, retaining edits and overlapping chunks.
            if (!old.view.SameRadii(config.view) || old.view.lod!=config.view.lod) {
                SetLimits(terrain_.Budget().limit);
                syncNeeded_=true;
            }
            terrain_.UpdateView(config);
            weatherRefresh_=true;
            publishing_=true;
            return;
        }
        resetScene_=true;
        if (config.SaveKey()!=old.SaveKey()) weather_.Reset();
        const auto start = Clock::now();
        SetLimits(terrain_.Budget().limit);
        terrain_.Open(world_, config);
        pattern_ = ChunkPattern::Terrain;
        syncNeeded_ = true;
        timings_.generationMs += Milliseconds(Clock::now()-start).count();
    }

    Voxels::SavedCamera VoxelModule::Viewpoint(const Scene& scene,const Voxels::WorldSave& save) const {
        // F5-F7 use a separate camera offset and must not move the saved player.
        if (pattern_!=ChunkPattern::Terrain && save.Camera()) return *save.Camera();
        const auto tr=scene.ActiveCamera()->gameObject->GetTransform();
        return {origin_,tr->GetWorldPosition(),tr->GetEulerAngels(),streaming_};
    }

    void VoxelModule::Restore(Scene& scene,const Voxels::WorldConfig& config,Voxels::WorldSave& save) {
        terrain_.RestoreEdits(config,save.TakeEdits());
        OpenWorld(config);
        weather_.RestoreSnow(save.TakeSnow());
        if (const auto& saved=save.Camera()) {
            origin_=saved->origin;
            streaming_=saved->streaming;
            cameraOffsetY_=config.world.seaLevel-Voxels::WorldSettings{}.seaLevel;
            const auto camera=scene.ActiveCamera();
            const auto tr=camera->gameObject->GetTransform();
            tr->SetPosition(saved->position);
            tr->SetEulerRotate(VoxelCameraController::Upright(saved->angles));
            tr->Update();
            for (const auto& [c,item] : renderData_)
                if (item.entity) scene.FindObject(item.entity)->GetTransform()->SetPosition(RelativePosition(Voxels::FirstCell(c),origin_));
            std::shared_ptr<Component> view=camera;
            view->Update();
            syncNeeded_=true;
        } else UpdateOrigin(scene);
    }

    void VoxelModule::PrepareWeather(RenderScene& scene,double dt) {
        if (!SupportsWeather() || !scene.camera) return;
        const auto start = Clock::now();
        if (streaming_ && terrain_.Plan().radius>=2)
            scene.terrainRadius=float(terrain_.Plan().radius*Voxels::VoxelChunk::Size);
        weather_.Update(dt,scene.camera->position,origin_);
        scene.weather = &weather_.Sprites();
        scene.snowCover = &weather_.SnowCover();
        scene.overcast = weather_.Overcast();
        if (metrics_) {
            metrics_->weatherMs = Milliseconds(Clock::now()-start).count();
            metrics_->particles = weather_.ParticleCount();
            metrics_->weatherBytes = weather_.PoolBytes();
        }
    }

    void VoxelModule::ResetEdits() {
        terrain_.ClearEdits();
        Fill(ChunkPattern::Terrain);
    }

    void VoxelModule::SetMeshingMode(const MeshingMode mode) {
        if (mode_ == mode)
            return;
        mode_ = mode;
        world_.MarkAllDirty();
    }


    void VoxelModule::SetStreaming(bool enabled) {
        if (streaming_ == enabled) return;
        if (pattern_ != ChunkPattern::Terrain) Fill(ChunkPattern::Terrain);
        streaming_ = enabled;
        syncNeeded_ = true;
    }

    void VoxelModule::UpdateOrigin(Scene& scene) {
        const auto camera = scene.ActiveCamera();
        if (!camera) return;
        const auto tr = camera->gameObject->GetTransform();
        const int offset = pattern_ == ChunkPattern::Terrain
            ? terrain_.Config().world.seaLevel - Voxels::WorldSettings{}.seaLevel : 0;
        const bool changed = cameraOffsetY_ != offset;
        if (changed) {
            tr->AdjustPosition(0.f, static_cast<float>(offset - cameraOffsetY_), 0.f);
            cameraOffsetY_ = offset;
        }

        const auto pos = tr->GetWorldPosition();
        if (std::max({std::abs(pos.x), std::abs(pos.y), std::abs(pos.z)}) >= 128.f) {
            const auto next = Voxels::FirstCell(CameraChunk(pos, origin_));
            tr->AdjustPosition(RelativePosition(origin_, next));
            origin_ = next;
            for (const auto& [c, item] : renderData_)
                if (item.entity) scene.FindObject(item.entity)->GetTransform()->SetPosition(RelativePosition(Voxels::FirstCell(c), origin_));
            if (!renderData_.empty()) UpdateShadows(scene);
        } else if (!changed) return;

        // Refresh only the view matrix. Replaying the controller would move the camera twice.
        std::shared_ptr<Component> view = camera;
        view->Update();
    }

    void VoxelModule::UpdateWindow(Scene& scene, VoxelAssets& assets) {
        if (pattern_ != ChunkPattern::Terrain) return;
        const auto start = Clock::now();
        world_.KeepSideBorders(streaming_ && !terrain_.Config().stage6);
        if (streaming_) {
            const auto camera = scene.ActiveCamera();
            if (!camera) return;
            const auto pos = camera->gameObject->GetTransform()->GetWorldPosition();
            const auto center = StreamingCenter(CameraChunk(pos, origin_),terrain_.Config());
            if (!syncNeeded_ && terrain_.Following(center)) return;
            const auto previous=world_.Bounds();
            const bool prefetch=terrain_.Plan().prefetch;
            assets.ReclaimMeshes(syncNeeded_ ? 0 : MeshReserve());
            const auto frustum = CameraFrustum({camera->GetViewMatrix(), camera->GetProjectionMatrix()});
            terrain_.Follow(world_, center, [&](Voxels::ChunkCoord c) {
                return ChunkVisible(frustum, Matrix::CreateTranslation(RelativePosition(Voxels::FirstCell(c), origin_)));
            }, assets.MeshUsage()+Voxels::StreamMemory{waterFaces_*224,0});
            // Edits can cross a budget page boundary without moving the
            // window. Keep the collision snapshot and publish only the edits.
            if (!syncNeeded_ && previous==world_.Bounds() && prefetch==terrain_.Plan().prefetch) {
                timings_.generationMs += Milliseconds(Clock::now()-start).count();
                return;
            }
        } else {
            const auto& w = terrain_.Config().world;
            const int y = Voxels::ChunkIndex(w.seaLevel);
            int low = y, high = y;
            if (HasBiomeMaps()) {
                // Include one underground layer below the lowlands for cave mouths.
                const int underground = w.HasCaves() ? 1 : 0;
                low = std::max({y-4,Voxels::ChunkIndex(w.minY),
                                Voxels::ChunkIndex(w.seaLevel-(w.amplitude+3)/4)-underground});
                const int canopy = w.HasFeatures() ? Voxels::TerrainFeatures::MaxPlantHeight : 0;
                high = std::min({y+4,Voxels::ChunkIndex(w.maxY),
                                 Voxels::ChunkIndex(w.seaLevel+w.amplitude+canopy)});
            }
            terrain_.Move(world_, {-radius_, low, -radius_}, {radius_-1, high, radius_-1});
        }
        timings_.generationMs += Milliseconds(Clock::now()-start).count();
        syncNeeded_ = true;
    }

    void VoxelModule::Update(Scene& scene, VoxelAssets &assets, float dt) {
        UpdateOrigin(scene);
        UpdateBudget(assets);
        if (streaming_ || syncNeeded_) UpdateWindow(scene,assets);
        if (syncNeeded_ || resetScene_) {
            RetireChunks(scene,assets);
            weatherRefresh_=true;
            syncNeeded_=false;
            publishing_=true;
        }
        const bool uploadsFull = assets.UploadsFull();
        if (!terrain_.Idle()) {
            const auto start = Clock::now();
            const auto stats = terrain_.Pump(world_, uploadsFull, true, generationProbe_);
            timings_.generationMs += Milliseconds(Clock::now()-start).count();
            if (metrics_) {
                metrics_->generation = {static_cast<unsigned>(terrain_.Pending()), terrain_.InFlight(),
                                        stats.started, stats.applied, stats.stale, stats.paused,
                                        stats.prepareMs, stats.generateMs, stats.editMs, stats.transferMs,
                                        stats.readbackBytes};
            }
        }
        if (pattern_ == ChunkPattern::Terrain)
            terrain_.UpdateWater(world_,dt,false,&changes_);
        if (publishing_ || !fading_.empty() || !changes_.empty() || !staged_.empty())
            SyncObjects(scene,assets,dt);
        const auto cancelled = scheduler_.CancelStale(world_);
        if (metrics_) {
            metrics_->dirtyBefore = static_cast<unsigned>(world_.DirtyCount());
            metrics_->stale += cancelled;
        }
        if (world_.DirtyCount()) publishing_ = true;
        if (streaming_) {
            // An empty slot also replaces any old surface, without a GPU dispatch or worker.
            for (unsigned i = 0; i < EmptySlotsPerFrame; ++i) {
                const auto c = world_.NextDirty();
                if (!c || !world_.Chunks().at(*c).blocks.Empty()) break;
                StageMesh(assets, *c);
                world_.MarkMeshQueued(*c);
            }
        }
        if (!gpuMeshing_ && !uploadsFull) {
            const auto scheduled = scheduler_.Schedule(world_, mode_);
            if (metrics_) metrics_->scheduled += scheduled;
        }
    }

    void VoxelModule::Detach(Scene &scene, VoxelAssets &assets) {
        for (const auto &pair: renderData_) {
            const auto &item = pair.second;
            if (item.entity) scene.RemoveObject(item.entity);
            if (item.mesh) assets.RemoveMesh(item.mesh);
        }
        renderData_.clear();
        waterFaces_=0;
        fading_.clear();
        dynamicWater_.clear();
        for (const auto& [c, pending] : staged_) assets.RemoveMesh(pending.mesh);
        staged_.clear();
    }

    void VoxelModule::ToggleMeshingMode() {
        SetMeshingMode(mode_ == MeshingMode::Greedy
                           ? MeshingMode::Culling
                           : MeshingMode::Greedy);
    }

    void VoxelModule::ToggleGenerator(ID3D12CommandQueue* graphics, bool startup) {
        if (!generatorInitialized_) {
            try {
                terrain_.SetGenerator(std::make_shared<Voxels::GpuGenerator>(graphics));
                generatorInitialized_=true;
            } catch (const PEPEngine::Utils::DxException& error) {
                OutputDebugStringW(error.ToString().c_str());
                generatorUnavailable_=true;
                return;
            }
        }
        generatorUnavailable_=false;
        const bool refresh=!startup && pattern_==ChunkPattern::Terrain;
        terrain_.SetGpuGeneration(world_,!terrain_.GpuGeneration(),refresh);
        if (refresh) {
            publishing_=true;
            syncNeeded_=true;
        }
    }

    const wchar_t* VoxelModule::GeneratorName() const {
        if (pattern_!=ChunkPattern::Terrain) return L"Pattern";
        if (generatorUnavailable_) return L"CPU (GPU unavailable)";
        return terrain_.GpuGeneration() ? L"GPU" : L"CPU";
    }

    void VoxelModule::ToggleGpuMeshing() {
        gpuMeshing_ = !gpuMeshing_;
        SetLimits(terrain_.Budget().limit);
        world_.MarkAllDirty();
    }

    const char* VoxelModule::MesherName() const {
        if (gpuMeshing_) return mode_ == MeshingMode::Greedy ? "GPU Merge" : "GPU Culling";
        return mode_ == MeshingMode::Greedy ? "CPU Greedy" : "CPU Culling";
    }

    std::wstring VoxelModule::SurfaceStatus(const Scene& scene) const {
        const auto camera = scene.ActiveCamera();
        if (!camera || !HasBiomeMaps()) return {};
        const auto p = CameraCell(camera->gameObject->GetTransform()->GetWorldPosition(),origin_);
        const auto [c,local] = Voxels::Locate(p);
        auto text = L"    X " + std::to_wstring(p.x) + L" Y " + std::to_wstring(p.y) + L" Z " + std::to_wstring(p.z);
        if (const auto tile = terrain_.Columns(c)) {
            constexpr const wchar_t* names[] = {L"Plains",L"Forest",L"Desert",L"Snowy mountains"};
            const auto& column = tile->At(local.x,local.z);
            text += L"    Surface Y " + std::to_wstring(column.y) + L"    " +
                    names[static_cast<unsigned>(column.biome)] + L"    T " + std::to_wstring(column.temperature) +
                    L" H " + std::to_wstring(column.humidity);
        }
        return text;
    }

    void VoxelModule::Fill(const ChunkPattern pattern) {
        const auto start = Clock::now();
        if ((pattern == ChunkPattern::Terrain) != (pattern_ == ChunkPattern::Terrain))
            world_.BeginWorld();
        pattern_ = pattern;
        changes_.clear();
        weatherRefresh_=true;
        resetScene_=true;
        // F5-F7 replace the rendered terrain, but saves still belong to the world.
        if (pattern != ChunkPattern::Terrain) weather_.Suspend();
        if (pattern == ChunkPattern::Terrain) {
            terrain_.Reload(world_);
            if (streaming_ || HasBiomeMaps() ||
                cameraOffsetY_ != terrain_.Config().world.seaLevel - Voxels::WorldSettings{}.seaLevel)
                syncNeeded_ = true;
        } else {
            // Fixed benchmark patterns use the original bounds and random traversal order.
            terrain_.Cancel(world_);
            if (terrain_.Config().stage6) terrain_.ClearEdits();
            if (streaming_ || syncNeeded_ || world_.MinCell().y != 0 ||
                world_.EndCell().y != Voxels::VoxelChunk::Size || cameraOffsetY_ != 0) {
                streaming_ = false;
                world_.Resize({-radius_, 0, -radius_}, {radius_-1, 0, radius_-1});
                syncNeeded_ = true;
            }
            world_.SelectLods({},0,0,Voxels::VoxelChunk::Size-1);
            if (pattern == ChunkPattern::Random) {
                std::mt19937 rng{42u};
                const auto lo = world_.MinCell(), hi = world_.EndCell();
                for (int x = lo.x; x < hi.x; ++x)
                    for (int y = lo.y; y < hi.y; ++y)
                        for (int z = lo.z; z < hi.z; ++z)
                            world_.SetBlock({x, y, z}, (rng() & 1u) != 0);
            } else {
                // Both patterns repeat at every even-sized chunk boundary.
                constexpr int n = Voxels::VoxelChunk::Size;
                static_assert(n % 2 == 0);
                Voxels::VoxelChunk::Cells cells{};
                for (int x = 0; x < n; ++x)
                    for (int y = 0; y < n; ++y)
                        for (int z = 0; z < n; ++z)
                            if (pattern == ChunkPattern::Full || (x+y+z) % 2 == 0)
                                cells[(x*n+y)*n+z] = Voxels::BlockType::Grass;
                const auto blocks = Voxels::VoxelChunk::Pack(cells);
                for (const auto& pair : world_.Chunks()) world_.Replace(pair.first, blocks);
            }
        }
        timings_.generationMs += Milliseconds(Clock::now()-start).count();
    }

    void VoxelModule::CollectMeshes(VoxelAssets &assets) {
        if (assets.UploadsFull()) return;
        const auto stats = scheduler_.Collect(world_, [&](Voxels::ChunkTicket ticket, GeometryGenerator::MeshData&& data) {
            const auto c = ticket.coord;
            if (!CanStage(assets,VoxelAssets::MeshCost(data))) {
                world_.RetryMesh(c);
                return;
            }
            assets.QueueMesh(StageMesh(assets, c), std::move(data), MeshLayout::VoxelQuads,
                             [this, ticket] { return world_.Version(ticket.coord) == ticket; },
                             metrics_ ? world_.Chunks().at(c).dirtySince : Profiling::TimePoint{});
        });
        timings_.meshMs += stats.meshMs;
        timings_.rebuilt += stats.finished;
        if (metrics_) metrics_->stale += stats.stale;
        // Drain invalidated worker results even after switching to GPU.
        if (!gpuMeshing_ || !world_.DirtyCount()) return;
        using Budget = Voxels::UploadBudget;
        const auto start = Clock::now();
        for (unsigned i = 0; i < GpuBuildsPerFrame && i+stats.finished < Budget::PerFrame &&
             stats.bytes + (i+1)*Voxels::GpuMeshInput::MaxBytes <= Budget::BytesPerFrame; ++i) {
            const auto next = world_.NextDirty();
            if (!next) break;
            const auto c = *next;
            const auto& state=world_.Chunks().at(c);
            // A nonempty job can expose an empty slot partway through this
            // batch. Publish it just like the leading empty slots in Update.
            if (streaming_ && state.blocks.Empty()) {
                StageMesh(assets,c);
                world_.MarkMeshQueued(c);
                continue;
            }
            const auto ticket = world_.Version(c);
            if (!CanStage(assets,{0,Voxels::StreamBudget::Page})) break;
            Voxels::VoxelChunk scratch;
            const auto snapshot=state.generated ? world_.Neighbors(c) : world_.MeshNeighbors(c,scratch);
            const bool merge=mode_==MeshingMode::Greedy || state.lod.level;
            const auto lod=Voxels::ChunkLod::Invariant(state.blocks) ? Voxels::ChunkLod{} : state.lod;
            assets.QueueGpuMesh(StageMesh(assets, c), snapshot, merge,
                                [this, ticket] { return world_.Version(ticket.coord) == ticket; },
                                metrics_ ? world_.Chunks().at(c).dirtySince : Profiling::TimePoint{},
                                state.generated,lod);
            if (metrics_) ++metrics_->scheduled;
            world_.MarkMeshQueued(c);
            ++timings_.rebuilt;
        }
        timings_.meshMs += Milliseconds(Clock::now()-start).count();
    }

    void VoxelModule::EditAt(const Scene &scene, const CameraView &view, const int x, const int y, const int width,
                             const int height,
                             const bool place, const bool throughWater) {
        if (x < 0 || y < 0 || x >= width || y >= height)
            return;
        const auto unproject = [&](const float depth) {
            const auto pixel = DirectX::XMVectorSet(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, depth, 1.0f);
            return Vector3(DirectX::XMVector3Unproject(
                pixel, 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height),
                0.0f, 1.0f, view.projection, view.view, DirectX::XMMatrixIdentity()));
        };
        const auto origin = unproject(0.0f);
        const auto direction = unproject(0.5f) - origin;
        const auto limits = pattern_ == ChunkPattern::Terrain ? &terrain_.Config().world : nullptr;
        const auto water = throughWater ? Voxels::WaterPick::Through : Voxels::WaterPick::Surface;
        const auto hit = Voxels::Raycast(world_, origin, direction, origin_, limits, water);
        if (!hit || (place && !hit->placement))
            return;

        const auto target = place ? *hit->placement : hit->block;
        // A newly requested layer may already contain blocks but have no visible mesh yet.
        const auto editable=[&](Voxels::Cell p) {
            const auto c=Voxels::Locate(p).chunk;
            const auto it=renderData_.find(c);
            return it!=renderData_.end() && it->second.lod<=0 && !world_.Chunks().at(c).lod.level;
        };
        if (!editable(hit->block) || !editable(target)) return;
        Edit(target, place ? selected_ : Voxels::BlockType::Air);
    }
}
