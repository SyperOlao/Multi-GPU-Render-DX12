#include "../src/Profiling/ProfileData.h"
#include "../src/Profiling/ProfileLog.h"
#include <chrono>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
    void Check(bool success, const char* message) {
        if (!success) throw std::runtime_error(message);
    }

    void TestDurations() {
        using namespace Profiling;
        // The large gap between the generation batch and rendering is queue idle time.
        Timestamps ticks{1, 21, 100, 100, 110, 125, 135, 150, 151, 158, 163, 165};
        const auto times = Decode(ticks, 10000, true, true);
        Check(times && (*times)[0] == 0 && (*times)[1] == 1 && (*times)[2] == 1.5 &&
              std::abs((*times)[5] - .1) < 1e-8, "tick conversion / pass order");
        Check((*times)[Index(Pass::Generation)] == 2 && (*times)[Index(Pass::PresentBarrier)] == .5 &&
              std::abs((*times)[Index(Pass::ProfilerHud)] - .7) < 1e-8 &&
              (*times)[Index(Pass::Resolve)] == .2 && std::abs(GpuTotal(*times) - 8.5) < 1e-8,
              "batch, HUD, final barriers and queries counted once without the submission gap");
        Check(!Decode(ticks, 0, true, true), "zero frequency");
        ticks[1] = 101;
        Check(!Decode(ticks, 10000, true, true), "generation ended after graphics started");
        ticks[1] = 0;
        Check(!Decode(ticks, 10000, true, true), "backwards generation timestamps");
        ticks.back() = 0;
        Check(!Decode(ticks, 10000, false, true), "backwards resolve timestamps");
        const auto hidden = Decode(ticks, 10000, false, false);
        Check(hidden && !(*hidden)[Index(Pass::Generation)] && !(*hidden)[Index(Pass::ProfilerHud)] &&
              (*hidden)[Index(Pass::Resolve)] == .5 && std::abs(GpuTotal(*hidden) - 6.3) < 1e-8,
              "hidden HUD or inactive generation used stale timestamps");
        ticks[3] = 90;
        Check(!Decode(ticks, 10000, false, false), "backwards graphics ticks");
        Check(GpuElapsedMs(UINT64_MAX - 1, UINT64_MAX, 1000) == 1, "long-running queue lost tick precision");
        Check(std::isnan(GpuElapsedMs(12, 9, 1000)) && std::isnan(GpuElapsedMs(1, 2, 0)),
              "invalid job timestamps must not wrap or divide by zero");
    }

    void TestPresentRate() {
        using namespace Profiling;
        using namespace std::chrono_literals;
        PresentRate rate;
        auto now=TimePoint{};
        rate.Present(now);
        for (int i=0;i<500;++i) {
            now+=2ms;
            rate.Present(now);
        }
        Check(rate.Refresh() && rate.FrameMs()==2,"fast presentation window");
        for (int i=0;i<3;++i) {
            now+=402ms;
            rate.Present(now);
        }
        Check(rate.Refresh() && rate.FrameMs()==402 && !rate.Refresh(),"old fast frames distorted FPS");
        rate.Reset();
        rate.Present(now+5s);
        Check(!rate.Refresh() && !rate.FrameMs(),"pause counted as a rendered frame");
        rate.Present(now+6200ms);
        Check(rate.Refresh() && rate.FrameMs()==1200,"single long frame hidden");
    }

    void TestWindow() {
        using namespace Profiling;
        History h;
        Sample sample;
        h.Push(sample);
        Check(h.Summarize().frameMs == 0, "missing first frame");
        Check(!h.LastChange(), "no startup edit");
        for (int i = 1; i <= 100; ++i) {
            sample.work.rebuilt = i == 50 ? 4 : 0;
            sample.frameMs = i;
            sample.acquireMs = 0.125;
            if (i == 100) sample.gpu = PassTimes{1, 2, 3, 4, 5, 6};
            h.Push(sample);
        }
        auto s = h.Summarize();
        Check(s.frameMs == 50.5 && s.p99Ms == 99, "mean / nearest rank");
        Check(s.gpuSamples == 1 && s.gpu[4] == 5, "invalid GPU data must not bias average");
        sample.frameMs = 2;
        for (unsigned i = 0; i < History::Capacity; ++i) h.Push(sample);
        s = h.Summarize();
        Check(h.Frames().size() == History::Capacity && s.frameMs == 2 && s.p99Ms == 2 &&
              s.acquireMs == 0.125, "window eviction");
        Check(h.LastChange() && h.LastChange()->frameMs == 50, "last edit must survive window eviction");
        sample.work.generationMs = .001;
        sample.metrics.generation.pending = 7;
        sample.metrics.generation.paused = true;
        h.Push(sample);
        Check(h.LastChange()->frameMs == 50, "polling the upload backlog replaced the last change");
        sample.metrics.generation.applied = 1;
        h.Push(sample);
        Check(h.LastChange()->frameMs == 2, "accepted generation during upload pressure");
    }

    void TestPipeline() {
        using namespace Profiling;
        using namespace std::chrono_literals;
        const auto start = TimePoint{} + 1s;
        WorkerMeter meter;
        meter.Start(0, start - 10ms);
        auto initial = meter.Sample(2, start);
        Check(!initial.Utilization() && initial.active == 1 && !initial.busyMs, "no interval before first sample");
        meter.Start(1, start + 2ms);
        meter.Stop(0, start + 4ms);
        auto s = meter.Sample(2, start + 10ms);
        Check(s.active == 1 && s.intervalMs == 10 && s.threadMs[0] == 4 && s.threadMs[1] == 8 &&
              s.Utilization() == 60., "overlapping workers and warmup exclusion");
        meter.Stop(1, start + 15ms);
        s = meter.Sample(2, start + 20ms);
        Check(s.busyMs == 5 && s.Utilization() == 25. && !s.active, "job spans samples");
        Check(!WorkerSample{}.Utilization(), "synchronous mesher has no pool");
        WorkerMeter zero;
        zero.Sample(1, {});
        zero.Start(0, {});
        Check(zero.Sample(1, start).Utilization() == 100., "worker starting at clock epoch");
        zero.Stop(0, start);
        Check(!zero.Sample(1, start).Utilization(), "zero-length worker interval");
        FirstDraws draws;
        auto a = start + 3ms, b = start, c = start + 6ms;
        draws.Observe(a);
        draws.Observe(a);
        draws.Observe(b);
        draws.Observe(c);
        auto delay = draws.AtPresent(start + 10ms);
        Check(delay.count == 3 && delay.Mean() == 7 && delay.maxMs == 10, "one latency per version");
        Check(!FirstDraws{}.AtPresent(start).count, "no visible mesh");
    }

    void TestCsv() {
        using namespace Profiling;
        std::stringstream csv;
        WriteHeader(csv);
        Sample sample;
        sample.id = 41;
        WriteRow(csv, sample);
        sample.id = 42;
        sample.frameMs = 5.4;
        sample.metrics.weatherMs=1.5;
        sample.metrics.particles=1431;
        sample.metrics.displayFrameMs=402.5;
        sample.metrics.lod={8,16,24};
        sample.metrics.activeRadius=7;
        sample.metrics.prefetch=true;
        sample.metrics.terrainRam=4294967300ULL;
        sample.gpu = PassTimes{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
        sample.overlay = true;
        sample.metrics.workers.count = 1;
        sample.metrics.generation = {123, 8, 0, 3, 2, true, 1.25, 2., .25, .75, 12288};
        sample.metrics.gpuGeneration = true;
        sample.metrics.uploads.gpuMeshMs = 3.5;
        sample.metrics.workers.intervalMs = 10;
        sample.metrics.workers.busyMs = sample.metrics.workers.threadMs[0] = 4;
        sample.firstDraw = {2, 14, 9};
        sample.memory.local = 4294967297ULL;
        sample.memory.nonLocal = 0;
        WriteRow(csv, sample);
        std::string header, first, second;
        std::getline(csv, header);
        std::getline(csv, first);
        std::getline(csv, second);
        auto columns = [](const auto& line) { return std::count(line.begin(), line.end(), ',') + 1; };
        Check(columns(header) == 96 && columns(first) == columns(header) && columns(second) == columns(header),
              "CSV width");
        Check(header.find("generation_pending,generation_in_flight") != std::string::npos &&
              second.find(",123,8,0,3,2,1") != std::string::npos, "Terrain counters");
        Check(header.find("weather_ms,particles,display_frame_ms")!=std::string::npos &&
              second.find(",1.500000,1431,402.500000")!=std::string::npos,"weather and display timing");
        Check(header.find("lod0,lod1,lod2,active_radius_xz,prefetch,terrain_ram_bytes")!=std::string::npos &&
              second.find(",8,16,24,7,1,4294967300,0,0,0")!=std::string::npos,"LOD and terrain budgets");
        Check(header.find("block_readback_ms,block_readback_bytes,gpu_mesh_ms")!=std::string::npos &&
              second.find(",1,1.250000,2.000000,0.250000,0.750000,12288,3.500000")!=std::string::npos,
              "Generation and meshing stages");
        Check(first.find("41,0,0,0,,") == 0 && first.find(",,,,,,,,") != std::string::npos, "missing data");
        Check(second.find(",40.000000,40.000000,,,,") != std::string::npos, "worker utilization");
        Check(second.find(",2,7.000000,9.000000,,,4294967297,,0,") != std::string::npos, "latency / memory");
        Check(second.find("42,0,0,1,5.400000,") == 0 && second.find(",6.000000,55.000000,") != std::string::npos,
              "CSV units / GPU total");
        Check(header.find("gpu_mesh_ms,gpu_generation_ms,gpu_profiler_ms,gpu_present_barrier_ms,gpu_resolve_ms") !=
              std::string::npos && second.find(",3.500000,10.000000,7.000000,8.000000,9.000000") != std::string::npos &&
              first.substr(first.size()-4) == ",,,,", "new GPU fields must follow the original 92 columns");
        sample.metrics.generation.generateMs += GpuElapsedMs(12, 9, 1000);
        sample.metrics.uploads.gpuMeshMs += GpuElapsedMs(0, 0, 0);
        WriteRow(csv, sample);
        std::string partial;
        std::getline(csv, partial);
        Check(columns(partial) == columns(header) &&
              partial.find(",1,1.250000,,0.250000,0.750000,12288,,10.000000") != std::string::npos,
              "incomplete job timings must leave empty CSV fields");
    }

    void TestLog() {
        namespace fs = std::filesystem;
        const auto name = L"profile-test-\u0416-" +
            std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());
        const auto folder = fs::temp_directory_path() / name;
        const auto csv = folder / "test.csv";
        const auto part = folder / "test.csv.part";
        Profiling::ProfileLog log(csv);
        Check(log.Ready() && fs::exists(part) && !fs::exists(csv), "incomplete capture must stay hidden");
        Check(!Profiling::ProfileLog(csv).Ready(), "cannot replace an in-progress capture");
        Profiling::Sample sample;
        sample.id = 73;
        Check(log.Append(sample) && log.Finish(), "write and finalize");
        Check(fs::exists(csv) && !fs::exists(part), "publish complete CSV");
        Check(!Profiling::ProfileLog(csv).Ready(), "cannot replace a previous capture");
        std::ifstream input(csv);
        std::string header, row;
        std::getline(input, header);
        std::getline(input, row);
        Check(header.find("frame,width,") == 0 && row.find("73,") == 0, "persisted frame");
        input.close();
        Profiling::ProfileLog empty(folder / "empty.csv");
        Check(empty.Ready() && empty.Finish() && !fs::exists(folder / "empty.csv"), "ignore empty sessions");
        fs::remove(csv);
        fs::remove(folder);
    }
}

int main() {
    try {
        TestDurations();
        TestPresentRate();
        TestWindow();
        TestPipeline();
        TestCsv();
        TestLog();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
