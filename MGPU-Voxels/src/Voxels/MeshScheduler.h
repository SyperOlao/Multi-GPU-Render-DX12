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
    struct UploadBudget {
        static constexpr unsigned PerFrame = 4;
        static constexpr std::size_t BytesPerFrame = 5 * 1024 * 1024;
        static constexpr unsigned MaxTransfers = 3 * PerFrame;
        static constexpr std::size_t MaxBytes = 3 * BytesPerFrame;

        // Reserve room for a whole frame before accepting more CPU or GPU meshes.
        static bool Full(std::size_t transfers, std::size_t bytes) {
            return transfers > MaxTransfers - PerFrame || bytes > MaxBytes - BytesPerFrame;
        }
    };

    class MeshScheduler {
    public:
        static constexpr unsigned BuildsPerFrame = 4;
        static constexpr unsigned MaxWorkers = 4;
        static constexpr unsigned MaxJobs = 8;
        struct Stats {
            unsigned finished = 0, stale = 0;
            std::size_t bytes = 0;
            double meshMs = 0;
        };
        using Publish = std::function<void(ChunkTicket, GeometryGenerator::MeshData&&)>;

        MeshScheduler();
        ~MeshScheduler();
        // Only the main thread touches the live world and the GPU upload queue.
        unsigned Schedule(VoxelWorld& world, Common::MeshingMode mode);
        unsigned CancelStale(const VoxelWorld& world);
        Stats Collect(const VoxelWorld& world, const Publish& publish);
        void TrackWorkers(bool enabled);
        Profiling::WorkerSample SampleWorkers();
        bool Idle() const { return outstanding_ == 0; }

    private:
        struct Job {
            ChunkTicket ticket;
            Common::MeshingMode mode;
            ChunkLod lod;
            VoxelChunk center;
            VoxelChunk sides[6];
        };
        struct Result {
            ChunkTicket ticket;
            GeometryGenerator::MeshData mesh;
            double ms = 0;
            std::exception_ptr error;
        };

        void Work(unsigned id);
        static_assert(MaxWorkers <= Profiling::WorkerSample::Capacity);
        std::optional<Profiling::WorkerMeter> workerMeter_;
        std::array<bool, MaxWorkers> running_{};
        void Stop();
        std::vector<std::thread> workers_;
        std::mutex mutex_;
        std::condition_variable wake_;
        std::deque<Job> jobs_;
        std::queue<Result> ready_;
        unsigned outstanding_ = 0;
        bool stopping_ = false;
    };
}
