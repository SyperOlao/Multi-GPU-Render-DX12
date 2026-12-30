#include "MeshScheduler.h"
#include <algorithm>
#include <chrono>

namespace Voxels {
    namespace {
        std::size_t Bytes(const GeometryGenerator::MeshData& mesh) {
            return mesh.Vertices.size() * sizeof(Vertex) + mesh.Indices32.size() * sizeof(DWORD);
        }
        // Even a pessimistic six faces per cell must fit without breaking the cap.
        static_assert(6ULL * VoxelChunk::Volume * (4 * sizeof(Vertex) + 6 * sizeof(DWORD))
                      <= UploadBudget::BytesPerFrame);
    }

    MeshScheduler::MeshScheduler() {
        const auto count = std::clamp(std::thread::hardware_concurrency() / 2, 1u, MaxWorkers);
        try {
            for (unsigned i = 0; i < count; ++i)
                workers_.emplace_back(&MeshScheduler::Work, this, i);
        } catch (...) {
            Stop();
            throw;
        }
    }

    MeshScheduler::~MeshScheduler() { Stop(); }

    void MeshScheduler::Stop() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        for (auto& worker : workers_) worker.join();
    }

    void MeshScheduler::TrackWorkers(bool enabled) {
        std::lock_guard lock(mutex_);
        if (!enabled) {
            workerMeter_.reset();
            return;
        }
        // A task can already be in progress when profiling is enabled.
        const auto now = std::chrono::steady_clock::now();
        workerMeter_.emplace();
        workerMeter_->Sample(static_cast<unsigned>(workers_.size()), now);
        for (unsigned i = 0; i < workers_.size(); ++i)
            if (running_[i]) workerMeter_->Start(i, now);
    }

    Profiling::WorkerSample MeshScheduler::SampleWorkers() {
        std::lock_guard lock(mutex_);
        if (!workerMeter_) return {};
        auto s = workerMeter_->Sample(static_cast<unsigned>(workers_.size()), std::chrono::steady_clock::now());
        s.queued = static_cast<unsigned>(jobs_.size());
        s.ready = static_cast<unsigned>(ready_.size());
        return s;
    }

    void MeshScheduler::Work(unsigned id) {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
                if (stopping_) return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
                running_[id] = true;
                if (workerMeter_) workerMeter_->Start(id, std::chrono::steady_clock::now());
            }
            const auto start = std::chrono::steady_clock::now();
            Result result{job.ticket};
            try {
                if (job.lod.level) job.center=job.lod.Reduce(job.center);
                const auto& s = job.sides;
                const ChunkNeighbors snapshot{job.center, &s[0], &s[1], &s[2], &s[3], &s[4], &s[5]};
                result.mesh = job.lod.level || job.mode == Common::MeshingMode::Greedy
                    ? VoxelMesher::BuildBinaryGreedy(snapshot) : VoxelMesher::BuildCulling(snapshot);
            } catch (...) {
                result.error = std::current_exception();
            }
            const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
            result.ms = elapsed.count();
            std::lock_guard lock(mutex_);
            running_[id] = false;
            if (workerMeter_) workerMeter_->Stop(id, std::chrono::steady_clock::now());
            ready_.push(std::move(result));
        }
    }

    MeshScheduler::Stats MeshScheduler::Collect(const VoxelWorld& world, const Publish& publish) {
        Stats stats;
        while (stats.finished < UploadBudget::PerFrame && outstanding_) {
            Result result;
            {
                std::lock_guard lock(mutex_);
                if (ready_.empty() || stats.bytes + Bytes(ready_.front().mesh) > UploadBudget::BytesPerFrame) break;
                result = std::move(ready_.front());
                ready_.pop();
            }
            --outstanding_;
            ++stats.finished;
            stats.meshMs += result.ms;
            if (!(world.Version(result.ticket.coord) == result.ticket)) {
                ++stats.stale;
                continue;
            }
            if (result.error) std::rethrow_exception(result.error);
            stats.bytes += Bytes(result.mesh);
            publish(result.ticket, std::move(result.mesh));
        }

        return stats;
    }

    unsigned MeshScheduler::CancelStale(const VoxelWorld& world) {
        if (!outstanding_) return 0;
        std::lock_guard lock(mutex_);
        const auto first = std::remove_if(jobs_.begin(), jobs_.end(), [&](const Job& job) {
            return !(world.Version(job.ticket.coord) == job.ticket);
        });
        const auto count = static_cast<unsigned>(jobs_.end() - first);
        jobs_.erase(first, jobs_.end());
        outstanding_ -= count;
        return count;
    }

    unsigned MeshScheduler::Schedule(VoxelWorld& world, Common::MeshingMode mode) {
        unsigned scheduled = 0;
        // Count queued, running and completed jobs together to bound retained mesh memory.
        while (scheduled < BuildsPerFrame && outstanding_ < MaxJobs) {
            const auto c = world.NextDirty();
            if (!c) break;
            const auto n = world.Neighbors(*c);
            Job job{world.Version(*c), mode, world.Chunks().at(*c).lod, n.center};
            const VoxelChunk* sides[]{n.minusX, n.plusX, n.minusY, n.plusY, n.minusZ, n.plusZ};
            for (int i = 0; i < 6; ++i)
                if (sides[i]) job.sides[i] = *sides[i];
            {
                std::lock_guard lock(mutex_);
                jobs_.push_back(std::move(job));
            }
            world.MarkMeshQueued(*c);
            ++outstanding_;
            ++scheduled;
            wake_.notify_one();
        }
        return scheduled;
    }
}
