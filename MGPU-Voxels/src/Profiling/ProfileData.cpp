#include "ProfileData.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numeric>
#include <ostream>

namespace Profiling {
    std::optional<PassTimes> Decode(const Timestamps& ticks, std::uint64_t frequency, bool generated, bool overlay) {
        PassTimes result{};
        if (generated) {
            if (ticks[1] > ticks[GraphicsBegin]) return std::nullopt;
            result[Index(Pass::Generation)] = GpuElapsedMs(ticks[0], ticks[1], frequency);
            if (!std::isfinite(result[Index(Pass::Generation)])) return std::nullopt;
        }
        unsigned t = GraphicsBegin;
        for (unsigned i = 0; i < Index(Pass::Generation); ++i) {
            if (i == Index(Pass::ProfilerHud) && !overlay) continue;
            result[i] = GpuElapsedMs(ticks[t], ticks[t + 1], frequency);
            if (!std::isfinite(result[i])) return std::nullopt;
            ++t;
        }
        return result;
    }

    double GpuTotal(const PassTimes& times) {
        return std::accumulate(times.begin(), times.end(), 0.0);
    }

    void History::Push(const Sample& sample) {
        const auto& work = sample.work;
        if (sample.firstDraw.count) lastDraw_ = sample.firstDraw;
        // Polling a blocked queue costs CPU time but does not change a chunk.
        const auto& g = sample.metrics.generation;
        const bool generated = g.started || g.applied || (work.generationMs > 0 && !g.pending && !g.inFlight && !g.stale);
        if (work.rebuilt || work.uploadBytes || sample.metrics.scheduled || generated)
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
               "generation_stale,generation_paused,weather_ms,particles,display_frame_ms,"
               "lod0,lod1,lod2,active_radius_xz,prefetch,terrain_ram_bytes,terrain_vram_bytes,"
               "terrain_ram_limit_bytes,terrain_vram_limit_bytes,"
               "gpu_generation,terrain_prepare_ms,block_generation_ms,block_edits_ms,"
               "block_readback_ms,block_readback_bytes,gpu_mesh_ms,"
               "gpu_generation_ms,gpu_profiler_ms,gpu_present_barrier_ms,gpu_resolve_ms\n";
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
            for (unsigned i = 0; i < ScenePassCount; ++i) out << ',' << (*s.gpu)[i];
            out << ',' << GpuTotal(*s.gpu);
        } else {
            for (unsigned i = 0; i < ScenePassCount + 1; ++i) out << ',';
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
            << ',' << g.stale << ',' << g.paused << ',' << m.weatherMs << ',' << m.particles << ',';
        if (m.displayFrameMs>0) out << m.displayFrameMs;
        for (auto count : m.lod) out << ',' << count;
        out << ',' << m.activeRadius << ',' << m.prefetch << ',' << m.terrainRam << ',' << m.terrainVram
            << ',' << m.ramLimit << ',' << m.vramLimit;
        out << ',' << m.gpuGeneration << ',' << g.prepareMs;
        for (double ms : {g.generateMs, g.editMs, g.transferMs}) {
            out << ',';
            if (std::isfinite(ms)) out << ms;
        }
        out << ',' << g.readbackBytes << ',';
        if (std::isfinite(u.gpuMeshMs)) out << u.gpuMeshMs;
        for (Pass pass : {Pass::Generation, Pass::ProfilerHud, Pass::PresentBarrier, Pass::Resolve}) {
            out << ',';
            if (s.gpu) out << (*s.gpu)[Index(pass)];
        }
        out << '\n';
    }
}
