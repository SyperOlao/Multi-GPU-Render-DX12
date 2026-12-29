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
        Timestamps ticks{100, 100, 110, 125, 135, 150, 151};
        const auto times = Decode(ticks, 10000);
        Check(times && (*times)[0] == 0 && (*times)[1] == 1 && (*times)[2] == 1.5 &&
              std::abs((*times)[5] - .1) < 1e-8, "tick conversion / pass order");
        Check(!Decode(ticks, 0), "zero frequency");
        ticks[3] = 90;
        Check(!Decode(ticks, 10000), "backwards ticks");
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
    }

    void TestPipeline() {
        using namespace Profiling;
        using namespace std::chrono_literals;
        const auto start = TimePoint{} + 1s;
        WorkerMeter meter;
        meter.Start(0, start - 10ms);
        meter.Sample(2, start);
        meter.Start(1, start + 2ms);
        meter.Stop(0, start + 4ms);
        auto s = meter.Sample(2, start + 10ms);
        Check(s.active == 1 && s.intervalMs == 10 && s.threadMs[0] == 4 && s.threadMs[1] == 8 &&
              s.Utilization() == 60., "overlapping workers and warmup exclusion");
        meter.Stop(1, start + 15ms);
        s = meter.Sample(2, start + 20ms);
        Check(s.busyMs == 5 && s.Utilization() == 25. && !s.active, "job spans samples");
        Check(!WorkerSample{}.Utilization(), "synchronous mesher has no pool");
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
        sample.gpu = PassTimes{1, 2, 3, 4, 5, 6};
        sample.metrics.workers.count = 1;
        sample.metrics.generation = {123, 8, 0, 3, 2, true};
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
        Check(columns(header) == 73 && columns(first) == columns(header) && columns(second) == columns(header),
              "CSV width");
        Check(header.find("generation_pending,generation_in_flight") != std::string::npos &&
              second.find(",123,8,0,3,2,1") != std::string::npos, "Terrain counters");
        Check(first.find("41,0,0,0,,") == 0 && first.find(",,,,,,,,") != std::string::npos, "missing data");
        Check(second.find(",40.000000,40.000000,,,,") != std::string::npos, "worker utilization");
        Check(second.find(",2,7.000000,9.000000,,,4294967297,,0,") != std::string::npos, "latency / memory");
        Check(second.find("42,0,0,0,5.400000,") == 0 && second.find(",21.000000") != std::string::npos,
              "CSV units / GPU total");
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
        TestWindow();
        TestPipeline();
        TestCsv();
        TestLog();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
