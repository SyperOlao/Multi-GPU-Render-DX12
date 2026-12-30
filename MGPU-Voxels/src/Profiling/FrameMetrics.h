#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

// CPU-only instrumentation shared by the voxel pipeline and the optional profiler.
// No dependency on the renderer, CSV backend, ImGui or DX12.
namespace Profiling {
    using TimePoint = std::chrono::steady_clock::time_point;
    inline double ElapsedMs(TimePoint start, TimePoint end) {
        return std::chrono::duration<double, std::milli>(end - start).count();
    }

    // Keep an incomplete batch missing even after summing several jobs.
    // Subtract integer ticks first to preserve precision on long runs.
    inline double GpuElapsedMs(std::uint64_t begin, std::uint64_t end, std::uint64_t frequency) {
        if (!frequency || end < begin) return std::numeric_limits<double>::quiet_NaN();
        return (end - begin) * (1000.0 / frequency);
    }

    // The title and HUD read the same completed interval. GPU readback
    // latency and the number of samples in the graph cannot change the FPS.
    class PresentRate {
    public:
        void Present(TimePoint now) {
            if (!start_) start_=now;
            else ++count_;
            last_=now;
        }
        bool Refresh() {
            if (!count_) return false;
            const double elapsed=ElapsedMs(*start_,last_);
            if (elapsed<1000.) return false;
            frameMs_=elapsed/count_;
            count_=0;
            start_=last_;
            return true;
        }
        double FrameMs() const { return frameMs_; }
        void Reset() { *this={}; }
    private:
        std::optional<TimePoint> start_;
        TimePoint last_{};
        unsigned count_=0;
        double frameMs_=0;
    };

    struct WorkerSample {
        static constexpr unsigned Capacity = 4;
        unsigned count = 0, active = 0, queued = 0, ready = 0;
        double intervalMs = 0, busyMs = 0;
        std::array<double, Capacity> threadMs{};
        std::optional<double> Utilization() const {
            if (!count || intervalMs <= 0) return {};
            return 100 * busyMs / (intervalMs * count);
        }
    };

    // Called under the scheduler's existing lock. Split jobs at sample boundaries,
    // including jobs already in progress when a recording starts.
    class WorkerMeter {
    public:
        void Start(unsigned id, TimePoint now) { started_[id] = now; }
        void Stop(unsigned id, TimePoint now) {
            busy_[id] += ElapsedMs(*started_[id], now);
            started_[id] = {};
        }
        WorkerSample Sample(unsigned count, TimePoint now) {
            WorkerSample result;
            result.count = count;
            if (previous_) result.intervalMs = ElapsedMs(*previous_, now);
            for (unsigned i = 0; i < count; ++i) {
                if (started_[i]) {
                    ++result.active;
                    busy_[i] += ElapsedMs(*started_[i], now);
                    started_[i] = now;
                }
                if (previous_) result.threadMs[i] = busy_[i];
                busy_[i] = 0;
                result.busyMs += result.threadMs[i];
            }
            previous_ = now;
            return result;
        }
    private:
        std::optional<TimePoint> previous_;
        std::array<std::optional<TimePoint>, WorkerSample::Capacity> started_{};
        std::array<double, WorkerSample::Capacity> busy_{};
    };

    struct Latency {
        unsigned count = 0;
        double totalMs = 0, maxMs = 0;
        void Add(double ms) {
            ++count;
            totalMs += ms;
            if (ms > maxMs) maxMs = ms;
        }
        double Mean() const { return count ? totalMs / count : 0; }
    };

    // Consume a version's timestamp once. Keep only offsets until the CPU returns
    // from Present, so several first draws need neither a vector nor extra clocks.
    struct FirstDraws {
        TimePoint origin{};
        Latency delays;
        void Observe(TimePoint& dirtySince) {
            if (dirtySince == TimePoint{}) return;
            if (!delays.count) origin = dirtySince;
            delays.Add(ElapsedMs(dirtySince, origin));
            dirtySince = {};
        }
        Latency AtPresent(TimePoint now) const {
            if (!delays.count) return {};
            const double delta = ElapsedMs(origin, now);
            return {delays.count, delays.totalMs + delta * delays.count, delays.maxMs + delta};
        }
    };

    struct UploadMetrics {
        double packMs = 0, buffersMs = 0, dispatchMs = 0, publishMs = 0;
        std::uint64_t vertexBytes = 0, indexBytes = 0, inputBytes = 0, inFlightBytes = 0;
        unsigned pending = 0, inFlight = 0, published = 0, discarded = 0;
        Latency submitToPublish;
        double gpuMeshMs = 0;
    };

    struct GenerationMetrics {
        unsigned pending = 0, inFlight = 0, started = 0, applied = 0, stale = 0;
        bool paused = false;
        double prepareMs = 0, generateMs = 0, editMs = 0, transferMs = 0;
        std::uint64_t readbackBytes = 0;
    };

    struct FrameMetrics {
        bool restartWorkers = false;
        double displayFrameMs = 0;
        unsigned particles = 0;
        double weatherMs = 0;
        std::uint64_t weatherBytes = 0;
        bool gpuGeneration = false, gpuMeshing = false, greedy = false, streaming = false;
        unsigned resident = 0, dirtyBefore = 0, dirtyAfter = 0, scheduled = 0, stale = 0;
        std::array<unsigned,3> lod{};
        int activeRadius=0;
        bool prefetch=false;
        std::uint64_t terrainRam=0,terrainVram=0,ramLimit=0,vramLimit=0;
        WorkerSample workers;
        GenerationMetrics generation;
        UploadMetrics uploads;
        FirstDraws firstDraws;
    };
}
