#pragma once
#include "VoxelTerrain.h"
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>

namespace Voxels {
    // The owner submits independent snapshots. Workers never access TerrainStream or VoxelWorld.
    class GenerationQueue {
    public:
        using Generator = std::function<VoxelChunk::Cells(ChunkCoord, const WorldSettings&,
                                                          std::shared_ptr<const SurfaceTile>&)>;
        struct Edit {
            std::uint16_t cell;
            BlockType type;
        };
        struct Job {
            ChunkTicket ticket;
            WorldSettings settings;
            std::vector<Edit> edits;
            std::shared_ptr<const SurfaceTile> surface;
        };
        struct Result {
            ChunkTicket ticket;
            VoxelChunk blocks;
            std::vector<Edit> originals;
            std::shared_ptr<const SurfaceTile> surface;
            std::exception_ptr error;
        };

        static constexpr unsigned MaxWorkers = 2;
        static constexpr unsigned MaxJobs = 16;
        static constexpr std::size_t MaxBytes = 512 * 1024;
        // Reserve even the dense edit case, scratch cells and the packed output together.
        static constexpr std::size_t BytesPerJob = sizeof(Job) + sizeof(Result) + sizeof(SurfaceTile) +
            VoxelChunk::Volume * (sizeof(Edit) + 2 * sizeof(BlockType));
        static_assert(BytesPerJob <= MaxBytes);

        explicit GenerationQueue(Generator generate = VoxelTerrain::GenerateChunk, unsigned workers = MaxWorkers);
        ~GenerationQueue();
        bool Full() const {
            return outstanding_ >= MaxJobs || (outstanding_ + 1) * BytesPerJob > MaxBytes;
        }
        unsigned Outstanding() const { return outstanding_; }
        void Submit(Job job, bool urgent);
        std::optional<Result> Pop();
        std::vector<ChunkTicket> CancelQueued(std::optional<ChunkCoord> only = {});

    private:
        void Work();
        void Stop();
        Generator generate_;
        std::vector<std::thread> workers_;
        std::mutex mutex_;
        std::condition_variable wake_;
        std::deque<Job> jobs_;
        std::deque<Result> ready_;
        unsigned outstanding_ = 0; // Owner only, includes running and uncollected jobs.
        bool stopping_ = false;
    };
}
