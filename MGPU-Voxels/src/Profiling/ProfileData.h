#pragma once
#include "Profiler.h"
#include <array>
#include <deque>
#include <iosfwd>
#include <optional>

namespace Profiling {
    constexpr unsigned Index(Pass pass) { return static_cast<unsigned>(pass); }
    constexpr unsigned PassCount = Index(Pass::Count);
    constexpr unsigned ScenePassCount = Index(Pass::ProfilerHud);
    // Two independent ranges. The gap between submissions is not GPU work.
    constexpr unsigned GraphicsBegin = 2;
    constexpr unsigned TimestampCount = GraphicsBegin + Index(Pass::Generation) + 1;
    using Timestamps = std::array<std::uint64_t, TimestampCount>;
    using PassTimes = std::array<double, PassCount>;
    std::optional<PassTimes> Decode(const Timestamps& ticks, std::uint64_t frequency, bool generated, bool overlay);
    double GpuTotal(const PassTimes& times);

    struct MemorySample {
        std::optional<std::uint64_t> workingSet, privateBytes, local, localBudget, nonLocal, nonLocalBudget;
    };

    struct Sample {
        std::uint64_t id = 0;
        int width = 0, height = 0;
        double frameMs = 0, updateMs = 0, acquireMs = 0, prepareMs = 0, recordSubmitMs = 0, presentMs = 0;
        Workload work{};
        std::optional<PassTimes> gpu;
        bool overlay = false;
        FrameMetrics metrics;
        MemorySample memory;
        Latency firstDraw;
    };

    struct Summary {
        double frameMs = 0, p99Ms = 0;
        double updateMs = 0, acquireMs = 0, prepareMs = 0, recordSubmitMs = 0, presentMs = 0;
        PassTimes gpu{};
        unsigned gpuSamples = 0;
    };

    class History {
    public:
        static constexpr unsigned Capacity = 240;
        void Push(const Sample& sample);
        Summary Summarize() const;
        const std::deque<Sample>& Frames() const { return frames_; }
        const std::optional<Sample>& LastChange() const { return change_; }
        const Latency& LastDraw() const { return lastDraw_; }
    private:
        std::deque<Sample> frames_;
        std::optional<Sample> change_;
        Latency lastDraw_;
    };

    void WriteHeader(std::ostream& out);
    void WriteRow(std::ostream& out, const Sample& sample);
}
