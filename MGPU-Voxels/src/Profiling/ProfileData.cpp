#include "ProfileData.h"
#include <algorithm>
#include <iomanip>
#include <locale>
#include <numeric>
#include <ostream>

namespace Profiling {
    std::optional<PassTimes> Decode(const Timestamps& ticks, std::uint64_t frequency) {
        if (!frequency || !std::is_sorted(ticks.begin(), ticks.end())) return std::nullopt;
        PassTimes result{};
        for (unsigned i = 0; i < PassCount; ++i)
            result[i] = (ticks[i + 1] - ticks[i]) * (1000.0 / frequency);
        return result;
    }

    void History::Push(const Sample& sample) {
        const auto& work = sample.work;
        if (sample.firstDraw.count) lastDraw_ = sample.firstDraw;
        if (work.rebuilt || work.uploadBytes || work.generationMs > 0 || work.meshMs > 0)
            change_ = sample;
        if (frames_.size() == Capacity) frames_.pop_front();
        frames_.push_back(sample);
    }

    Summary History::Summarize() const {
        Summary result;
        if (frames_.empty()) return result;
        std::array<double, Capacity> times;
        unsigned count = 0;
        for (const auto& f : frames_) {
            if (f.frameMs > 0) {
                times[count++] = f.frameMs;
                result.frameMs += f.frameMs;
            }
            result.updateMs += f.updateMs;
            result.acquireMs += f.acquireMs;
            result.prepareMs += f.prepareMs;
            result.recordSubmitMs += f.recordSubmitMs;
            result.presentMs += f.presentMs;
            if (f.gpu) {
                ++result.gpuSamples;
                for (unsigned i = 0; i < PassCount; ++i) result.gpu[i] += (*f.gpu)[i];
            }
        }
        if (count) {
            result.frameMs /= count;
            const auto index = (count * 99 + 99) / 100 - 1;
            std::nth_element(times.begin(), times.begin() + index, times.begin() + count);
            result.p99Ms = times[index];
        }
        const double n = static_cast<double>(frames_.size());
        result.updateMs /= n;
        result.acquireMs /= n;
        result.prepareMs /= n;
        result.recordSubmitMs /= n;
        result.presentMs /= n;
        if (result.gpuSamples)
            for (auto& ms : result.gpu) ms /= result.gpuSamples;
        return result;
    }

    void WriteHeader(std::ostream& out) {
        out.imbue(std::locale::classic());
        out << std::fixed << std::setprecision(6)
            << "frame,width,height,overlay,frame_ms,update_ms,acquire_ms,prepare_ms,record_submit_ms,"
               "present_ms,generation_ms,mesh_cpu_ms,upload_cpu_ms,upload_bytes,rebuilt,main_chunks,"
               "main_quads,voxel_draws,gpu_upload_ms,gpu_shadows_ms,gpu_normals_ms,gpu_ssao_blur_ms,"
               "gpu_main_ms,gpu_output_ms,gpu_total_ms,"
               "gpu_meshing,greedy,streaming,resident_chunks,dirty_before,dirty_after,scheduled,stale_meshes,"
               "worker_count,jobs_queued,jobs_active,jobs_ready,worker_interval_ms,worker_busy_ms,worker_busy_pct,"
               "worker_0_pct,worker_1_pct,worker_2_pct,worker_3_pct,"
               "uploads_pending,uploads_in_flight,in_flight_bytes,uploads_published,uploads_discarded,"
               "vertex_bytes,index_bytes,gpu_input_bytes,upload_pack_ms,upload_buffers_ms,upload_dispatch_ms,"
               "publish_cpu_ms,submit_publish_avg_ms,submit_publish_max_ms,"
               "first_draw_count,mesh_latency_avg_ms,mesh_latency_max_ms,"
               "working_set_bytes,private_bytes,local_usage_bytes,local_budget_bytes,"
               "nonlocal_usage_bytes,nonlocal_budget_bytes,"
               "generation_pending,generation_in_flight,generation_started,generation_applied,"
               "generation_stale,generation_paused\n";
    }

    void WriteRow(std::ostream& out, const Sample& s) {
        const auto& w = s.work;
        out << s.id << ',' << s.width << ',' << s.height << ',' << s.overlay << ',';
        if (s.frameMs > 0) out << s.frameMs;
        out << ',' << s.updateMs << ',' << s.acquireMs << ',' << s.prepareMs << ',' << s.recordSubmitMs
            << ',' << s.presentMs << ',' << w.generationMs << ',' << w.meshMs << ',' << w.uploadMs
            << ',' << w.uploadBytes << ',' << w.rebuilt << ',' << w.mainChunks << ',' << w.quads
            << ',' << w.voxelDraws;
        if (s.gpu) {
            for (double ms : *s.gpu) out << ',' << ms;
            out << ',' << std::accumulate(s.gpu->begin(), s.gpu->end(), 0.0);
        } else {
            for (unsigned i = 0; i < PassCount + 1; ++i) out << ',';
        }
        const auto& m = s.metrics;
        const auto& pool = m.workers;
        const auto& u = m.uploads;
        out << ',' << m.gpuMeshing << ',' << m.greedy << ',' << m.streaming << ',' << m.resident
            << ',' << m.dirtyBefore << ',' << m.dirtyAfter << ',' << m.scheduled << ',' << m.stale
            << ',' << pool.count << ',' << pool.queued << ',' << pool.active << ',' << pool.ready;
        if (const auto pct = pool.Utilization())
            out << ',' << pool.intervalMs << ',' << pool.busyMs << ',' << *pct;
        else out << ",,,";
        static_assert(WorkerSample::Capacity == 4);
        for (unsigned i = 0; i < WorkerSample::Capacity; ++i) {
            out << ',';
            if (i < pool.count && pool.intervalMs > 0) out << 100 * pool.threadMs[i] / pool.intervalMs;
        }
        out << ',' << u.pending << ',' << u.inFlight << ',' << u.inFlightBytes << ',' << u.published
            << ',' << u.discarded << ',' << u.vertexBytes << ',' << u.indexBytes << ',' << u.inputBytes
            << ',' << u.packMs << ',' << u.buffersMs << ',' << u.dispatchMs << ',' << u.publishMs;
        const auto latency = [&](const Latency& l) {
            if (l.count) out << ',' << l.Mean() << ',' << l.maxMs;
            else out << ",,";
        };
        latency(u.submitToPublish);
        out << ',' << s.firstDraw.count;
        latency(s.firstDraw);
        const auto& mem = s.memory;
        for (auto value : {mem.workingSet, mem.privateBytes, mem.local, mem.localBudget,
                           mem.nonLocal, mem.nonLocalBudget}) {
            out << ',';
            if (value) out << *value;
        }
        const auto& g = m.generation;
        out << ',' << g.pending << ',' << g.inFlight << ',' << g.started << ',' << g.applied
            << ',' << g.stale << ',' << g.paused << '\n';
    }
}
