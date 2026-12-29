//
// Created by SyperOlao on 15.12.2026.
//

#include "VoxelModule.h"
#include "Scene/Scene.h"
#include "Assets/VoxelAssets.h"
#include <cmath>
#include "Transform.h"
#include <random>
#include <chrono>
#include <stdexcept>
#include "Voxels/VoxelTerrain.h"

#include "Voxels/VoxelRaycast.h"

namespace Common {
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;

    VoxelModule::VoxelModule(const MeshingMode mode, int radius)
        : radius_(radius), world_({-radius, 0, -radius}, {radius-1, 0, radius-1}), mode_(mode) {
    }

    void VoxelModule::BeginMetrics(Profiling::FrameMetrics* metrics) {
        if ((metrics != nullptr) != (metrics_ != nullptr)) scheduler_.TrackWorkers(metrics != nullptr);
        metrics_ = metrics;
        world_.TrackDirtyTime(metrics != nullptr);
    }

    void VoxelModule::SampleQueues() {
        if (!metrics_) return;
        metrics_->greedy = mode_ == MeshingMode::Greedy;
        metrics_->resident = static_cast<unsigned>(world_.Chunks().size());
        metrics_->dirtyAfter = static_cast<unsigned>(world_.DirtyCount());
        metrics_->streaming = streaming_;
        metrics_->gpuMeshing = gpuMeshing_;
        metrics_->workers = scheduler_.SampleWorkers();
    }

    void VoxelModule::Attach(Scene &scene, VoxelAssets &assets) {
        Fill(ChunkPattern::Terrain);
        world_.MarkAllDirty();
        SyncObjects(scene, assets);
    }

    void VoxelModule::SyncObjects(Scene& scene, VoxelAssets& assets) {
        syncNeeded_ = false;
        for (auto it = renderData_.begin(); it != renderData_.end();) {
            if (world_.Revision(it->first)) {
                ++it;
                continue;
            }
            scene.RemoveObject(it->second.entity);
            assets.RemoveMesh(it->second.mesh);
            it = renderData_.erase(it);
        }
        for (const auto &pair: world_.Chunks()) {
            const auto c = pair.first;
            if (renderData_.count(c)) continue;
            const auto base = Voxels::FirstCell(c);
            auto object = MakeSceneObject(ObjectKind::Chunk);
            object->GetTransform()->SetPosition({
                static_cast<float>(base.x),
                static_cast<float>(base.y),
                static_cast<float>(base.z)
            });

            auto& item = renderData_.try_emplace(c).first->second;
            item.mesh = assets.CreateMeshSlot();
            item.entity = scene.AddObject(std::move(object));
            scene.SetRenderable(item.entity, {
                                    item.mesh, assets.MaterialIndex(BuiltinMaterial::Seamless)
                                });
        }
    }

    void VoxelModule::SetBlock(const int x, const int y, const int z, const bool solid) {
        terrain_.Edit(world_, {x, y, z}, solid ? Voxels::BlockType::Grass : Voxels::BlockType::Air);
    }

    void VoxelModule::SetMeshingMode(const MeshingMode mode) {
        if (mode_ == mode)
            return;
        mode_ = mode;
        world_.MarkAllDirty();
    }


    void VoxelModule::ToggleStreaming() {
        if (pattern_ != ChunkPattern::Terrain) Fill(ChunkPattern::Terrain);
        streaming_ = !streaming_;
        syncNeeded_ = true;
    }

    void VoxelModule::UpdateWindow(Scene& scene) {
        Voxels::ChunkCoord first{-radius_, 0, -radius_}, last{radius_-1, 0, radius_-1};
        if (streaming_) {
            const auto camera = scene.ActiveCamera();
            if (!camera) return;
            const auto pos = camera->gameObject->GetTransform()->GetWorldPosition();
            const auto index = [](float p) { return Voxels::ChunkIndex(static_cast<int>(std::floor(p + 0.5f))); };
            const int x = index(pos.x), z = index(pos.z);
            constexpr int range = 3;
            first = {x-range, 0, z-range};
            last = {x+range, 0, z+range};
        }
        if (!syncNeeded_ && first == world_.Chunks().begin()->first) return;
        const auto start = Clock::now();
        terrain_.Move(world_, first, last);
        timings_.generationMs += Milliseconds(Clock::now()-start).count();
        syncNeeded_ = true;
    }

    void VoxelModule::Update(Scene& scene, VoxelAssets &assets, float) {
        if (streaming_ || syncNeeded_) UpdateWindow(scene);
        if (syncNeeded_) {
            const auto lo = world_.MinCell(), hi = world_.EndCell();
            scene.SetShadowCenter(streaming_ ? Vector3{(lo.x+hi.x-1)*0.5f, 7.5f, (lo.z+hi.z-1)*0.5f}
                                             : Vector3::Zero);
            SyncObjects(scene, assets);
        }
        if (metrics_) metrics_->dirtyBefore = static_cast<unsigned>(world_.DirtyCount());
        if (!gpuMeshing_) {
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
    }

    void VoxelModule::ToggleMeshingMode() {
        SetMeshingMode(mode_ == MeshingMode::Greedy
                           ? MeshingMode::Culling
                           : MeshingMode::Greedy);
    }

    void VoxelModule::ToggleGpuMeshing() {
        gpuMeshing_ = !gpuMeshing_;
        world_.MarkAllDirty();
    }

    const char* VoxelModule::MesherName() const {
        if (gpuMeshing_) return mode_ == MeshingMode::Greedy ? "GPU Merge" : "GPU Culling";
        return mode_ == MeshingMode::Greedy ? "CPU Greedy" : "CPU Culling";
    }

    void VoxelModule::Fill(const ChunkPattern pattern) {
        const auto start = Clock::now();
        terrain_.ClearEdits();
        pattern_ = pattern;
        if (pattern == ChunkPattern::Terrain) {
            Voxels::VoxelTerrain::Fill(world_);
        } else {
            // Fixed benchmark patterns use the original bounds and random traversal order.
            if (streaming_ || syncNeeded_) {
                streaming_ = false;
                world_.Resize({-radius_, 0, -radius_}, {radius_-1, 0, radius_-1});
                syncNeeded_ = true;
            }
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
        const auto stats = scheduler_.Collect(world_, [&](Voxels::ChunkCoord c, std::uint64_t revision,
                                                              GeometryGenerator::MeshData&& data) {
            assets.QueueMesh(renderData_.at(c).mesh, std::move(data), MeshLayout::VoxelQuads,
                             [this, c, revision] { return world_.Revision(c) == revision; },
                             metrics_ ? world_.Chunks().at(c).dirtySince : Profiling::TimePoint{});
        });
        timings_.meshMs += stats.meshMs;
        timings_.rebuilt += stats.finished;
        if (metrics_) metrics_->stale += stats.stale;
        // Drain invalidated worker results even after switching to GPU.
        if (!gpuMeshing_ || !world_.DirtyCount()) return;
        static_assert(sizeof(Voxels::GpuMeshInput) * Voxels::MeshScheduler::BuildsPerFrame
                      <= Voxels::MeshScheduler::UploadBytesPerFrame);
        const auto start = Clock::now();
        for (auto i = stats.finished; i < Voxels::MeshScheduler::BuildsPerFrame; ++i) {
            const auto next = world_.NextDirty();
            if (!next) break;
            const auto c = *next;
            const auto revision = world_.Revision(c);
            assets.QueueGpuMesh(renderData_.at(c).mesh, world_.Neighbors(c), mode_ == MeshingMode::Greedy,
                                [this, c, revision] { return world_.Revision(c) == revision; },
                                metrics_ ? world_.Chunks().at(c).dirtySince : Profiling::TimePoint{});
            if (metrics_) ++metrics_->scheduled;
            world_.MarkMeshQueued(c);
            ++timings_.rebuilt;
        }
        timings_.meshMs += Milliseconds(Clock::now()-start).count();
    }

    void VoxelModule::EditAt(const Scene &scene, const CameraView &view, const int x, const int y, const int width,
                             const int height,
                             const bool place) {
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
        const auto hit = Voxels::Raycast(world_, origin, direction);
        if (!hit || (place && !hit->placement))
            return;

        const auto target = place ? *hit->placement : hit->block;
        terrain_.Edit(world_, target, place ? selected_ : Voxels::BlockType::Air);
    }
}
