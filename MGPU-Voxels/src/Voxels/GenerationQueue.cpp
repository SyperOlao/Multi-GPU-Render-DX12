#include "GenerationQueue.h"
#include <algorithm>
#include <stdexcept>

namespace Voxels {
    GenerationQueue::GenerationQueue(Generator generate, unsigned workers) : generate_(std::move(generate)) {
        const auto count = std::clamp(workers, 1u, MaxWorkers);
        try {
            for (unsigned i = 0; i < count; ++i)
                workers_.emplace_back(&GenerationQueue::Work, this);
        } catch (...) {
            Stop();
            throw;
        }
    }

    GenerationQueue::~GenerationQueue() { Stop(); }

    void GenerationQueue::Stop() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        for (auto& worker : workers_) worker.join();
    }

    void GenerationQueue::Submit(Job job, bool urgent) {
        if (Full() || job.edits.size() > VoxelChunk::Volume)
            throw std::logic_error("Terrain queue capacity exceeded");
        {
            std::lock_guard lock(mutex_);
            if (urgent) jobs_.push_front(std::move(job));
            else jobs_.push_back(std::move(job));
            ++outstanding_;
        }
        wake_.notify_one();
    }

    std::vector<ChunkTicket> GenerationQueue::CancelQueued(std::optional<ChunkCoord> only) {
        std::vector<ChunkTicket> cancelled;
        std::lock_guard lock(mutex_);
        for (auto it = jobs_.begin(); it != jobs_.end();) {
            if (only && !(it->ticket.coord == *only)) {
                ++it;
                continue;
            }
            cancelled.push_back(it->ticket);
            it = jobs_.erase(it);
            --outstanding_;
        }
        return cancelled;
    }

    std::optional<GenerationQueue::Result> GenerationQueue::Pop() {
        std::lock_guard lock(mutex_);
        if (ready_.empty()) return {};
        auto result = std::move(ready_.front());
        ready_.pop_front();
        --outstanding_;
        return result;
    }

    void GenerationQueue::Work() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
                if (stopping_) return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }

            Result result{job.ticket};
            try {
                result.surface = std::move(job.surface);
                using Clock = std::chrono::steady_clock;
                using Ms = std::chrono::duration<double,std::milli>;
                const auto start = Clock::now();
                const auto c = job.ticket.coord;
                if (job.gpu) {
                    if (!result.surface)
                        result.surface = std::make_shared<SurfaceTile>(VoxelTerrain::Columns(c,job.settings));
                    if (job.settings.HasFeatures())
                        result.sites = TerrainFeatures::PlantSites(FirstCell(c),*result.surface);
                    result.prepareMs = Ms(Clock::now()-start).count();
                    result.preparedForGpu = true;
                } else {
                    auto cells = generate_(c, job.settings, result.surface);
                    const auto generated = Clock::now();
                    result.generateMs = Ms(generated-start).count();
                    for (auto& edit : job.edits) std::swap(cells[edit.cell],edit.type);
                    result.editMs = Ms(Clock::now()-generated).count();
                    result.blocks = VoxelChunk::Pack(cells);
                }
                // During GPU preparation the edits are still inputs. Both
                // backends return the original IDs in this same allocation.
                result.originals = std::move(job.edits);
            } catch (...) {
                result.error = std::current_exception();
            }
            std::lock_guard lock(mutex_);
            ready_.push_back(std::move(result));
        }
    }
}
