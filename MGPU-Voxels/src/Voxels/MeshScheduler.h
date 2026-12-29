#pragma once
#include "Enums.h"
#include "Profiling/FrameMetrics.h"
#include "VoxelWorld.h"
#include "VoxelMesher.h"
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <array>
#include <optional>
#include <queue>
#include <thread>
#include <vector>

namespace Voxels {
    class MeshScheduler {
    public:
        static constexpr unsigned BuildsPerFrame = 4;
        static constexpr std::size_t UploadBytesPerFrame = 5 * 1024 * 1024;
        struct Stats {
            unsigned finished = 0, stale = 0;
            std::size_t bytes = 0;
            double meshMs = 0;
        };
        using Publish = std::function<void(ChunkCoord, std::uint64_t, GeometryGenerator::MeshData&&)>;

        MeshScheduler();
        ~MeshScheduler();
        // Only the main thread touches the live world and the GPU upload queue.
        unsigned Schedule(VoxelWorld& world, Common::MeshingMode mode);
        Stats Collect(const VoxelWorld& world, const Publish& publish);
        void TrackWorkers(bool enabled);
        Profiling::WorkerSample SampleWorkers();
        bool Idle() const { return outstanding_ == 0; }

    private:
        struct Job {
            ChunkCoord coord;
            std::uint64_t revision;
            Common::MeshingMode mode;
            VoxelChunk center;
            VoxelChunk sides[6];
        };
        struct Result {
            ChunkCoord coord;
            std::uint64_t revision;
            GeometryGenerator::MeshData mesh;
            double ms = 0;
            std::exception_ptr error;
        };

        void Work(unsigned id);
        static_assert(BuildsPerFrame <= Profiling::WorkerSample::Capacity);
        std::optional<Profiling::WorkerMeter> workerMeter_;
        std::array<bool, BuildsPerFrame> running_{};
        void Stop();
        std::vector<std::thread> workers_;
        std::mutex mutex_;
        std::condition_variable wake_;
        std::queue<Job> jobs_;
        std::queue<Result> ready_;
        unsigned outstanding_ = 0;
        bool stopping_ = false;
    };
}
