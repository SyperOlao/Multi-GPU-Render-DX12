#include "VoxelBenchmark.h"
#include "Modules/Voxels/VoxelModule.h"
#include "Voxels/VoxelTerrain.h"
#include "../../FrameResource.h"
#include "GDeviceFactory.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace Common {
    namespace {
        constexpr ChunkPattern Scenes[]{ChunkPattern::Full, ChunkPattern::Checkerboard, ChunkPattern::Terrain};
        constexpr int Frames = 240;
        constexpr unsigned RowsPerPage = 2048;
        using Ticks = std::array<UINT64, 3>;
        using Ms = std::chrono::duration<double, std::milli>;
    }

    VoxelBenchmark::VoxelBenchmark(int radius, ID3D12CommandQueue* queue) : radius_(radius) {
        rows_.reserve(RowsPerPage);
        ThrowIfFailed(queue->GetDevice(IID_PPV_ARGS(&device_)));
        ThrowIfFailed(queue->GetTimestampFrequency(&frequency_));
        const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 3, 0};
        ThrowIfFailed(device_->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries_)));
        AddReadbackPage();
        // Query memory for the device already rendering this scene.
        ThrowIfFailed(GDeviceFactory::GetFactory()->EnumAdapterByLuid(device_->GetAdapterLuid(),
                                                                     IID_PPV_ARGS(&adapter_)));
    }

    void VoxelBenchmark::AddReadbackPage() {
        const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_READBACK);
        const auto desc = CD3DX12_RESOURCE_DESC::Buffer(RowsPerPage * sizeof(Ticks));
        ComPtr<ID3D12Resource> page;
        ThrowIfFailed(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                      D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&page)));
        pages_.push_back(std::move(page));
    }

    Profiling::RenderProbe* VoxelBenchmark::BeginCommands(ID3D12GraphicsCommandList* cmd) {
        if (phase_ == Phase::Startup) return nullptr;
        if (rows_.size() == pages_.size() * RowsPerPage) AddReadbackPage();
        commands_ = cmd;
        commands_->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
        return this;
    }

    void VoxelBenchmark::Start(Profiling::Pass pass) {
        if (pass == Profiling::Pass::Shadows)
            commands_->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
    }

    void VoxelBenchmark::Finish() {
        // Resolve before the next direct list reuses the three timestamp indices.
        commands_->EndQuery(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2);
        commands_->ResolveQueryData(queries_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 3, pages_.back().Get(),
                                    rows_.size() % RowsPerPage * sizeof(Ticks));
        commands_ = nullptr;
    }

    void VoxelBenchmark::Submitted() {
        cpuSubmitMs_ = Ms(Clock::now() - frameStart_).count();
    }

    void VoxelBenchmark::Begin(VoxelModule& voxels) {
        frameStart_ = Clock::now();
        if (started_ || (phase_ != Phase::Fill && phase_ != Phase::Edit)) return;
        start_ = frameStart_;
        started_ = true;
        if (phase_ == Phase::Fill) {
            voxels.Fill(Scenes[scene_]);
        } else {
            // A solid surface cell in all three scenes, shared by two chunks.
            const int y = Scenes[scene_] == ChunkPattern::Terrain
                ? Voxels::VoxelTerrain::Height(0, 1, Voxels::VoxelTerrain::DefaultSeed) - 1 : 15;
            voxels.SetBlock(0, y, 1, index_ % 2 == 1);
        }
    }

    void VoxelBenchmark::SetCamera(CameraView& camera) const {
        const float t = phase_ == Phase::Motion ? DirectX::XM_2PI * index_ / Frames : 0;
        camera.position = {14 * std::sin(t), 24.0f, 16 + 6 * std::cos(t)};
        camera.view = DirectX::XMMatrixLookAtLH(camera.position, Vector3{0, 10, 0}, Vector3::Up);
    }

    bool VoxelBenchmark::End(VoxelModule& voxels, bool idle, const FrameResource& frame,
                             double uploadMs, std::size_t bytes) {
        const auto now = Clock::now();
        const auto stats = voxels.TakeTimings();
        if (phase_ != Phase::Startup) {
            const double latency = started_ && idle ? Ms(now - start_).count() : 0;
            DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
            ThrowIfFailed(adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory));
            rows_.push_back({scene_, phase_, index_, Ms(now - previous_).count(),
                             stats.generationMs, stats.meshMs, uploadMs, latency, bytes,
                             frame.mainQuads, stats.rebuilt, frame.mainChunks, frame.voxelDraws,
                             cpuSubmitMs_, memory.CurrentUsage, voxels.Terrain().GpuGeneration(),
                             metrics_.generation, metrics_.uploads.gpuMeshMs, metrics_.firstDraws.AtPresent(now)});
        }
        previous_ = now;
        switch (phase_) {
        case Phase::Startup:
            if (idle && ++index_ == 90) { phase_ = Phase::Fill; index_ = 0; }
            break;
        case Phase::Fill:
            if (idle) { started_ = false; phase_ = Phase::Warmup; }
            break;
        case Phase::Warmup:
            if (++index_ == 90) { phase_ = Phase::Motion; index_ = 0; }
            break;
        case Phase::Motion:
            if (++index_ == Frames) { phase_ = Phase::Edit; index_ = 0; }
            break;
        case Phase::Edit:
            if (!idle) break;
            started_ = false;
            if (++index_ == 12) {
                if (++scene_ == std::size(Scenes)) return true;
                phase_ = Phase::Fill;
                index_ = 0;
            }
            break;
        }
        return false;
    }

    void VoxelBenchmark::Save(int width, int height, const char* mesher) const {
        // One fence wait after the last measured Present, never inside a timed frame.
        std::vector<Ticks> ticks(rows_.size());
        for (std::size_t i = 0; i < ticks.size(); i += RowsPerPage) {
            const auto& page = pages_[i / RowsPerPage];
            const D3D12_RANGE range{0, std::min<std::size_t>(RowsPerPage, ticks.size()-i)*sizeof(Ticks)};
            void* data = nullptr;
            ThrowIfFailed(page->Map(0, &range, &data));
            std::memcpy(&ticks[i], data, range.End);
            const D3D12_RANGE noWrites{};
            page->Unmap(0, &noWrites);
        }
        constexpr const char* names[]{"F5", "F7", "F8"};
        constexpr const char* phases[]{"startup", "fill", "warmup", "motion", "edit"};
        std::ofstream file("voxel-benchmark.csv");
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file << "width,height,chunks,scene,phase,index,frame_ms,generation_ms,mesh_cpu_ms,"
                "upload_cpu_ms,latency_ms,bytes,quads,rebuilt,main_chunks,voxel_draws,mesher,"
                "cpu_submit_ms,gpu_ms,gpu_upload_ms,local_vram_bytes,gpu_generation,terrain_prepare_ms,"
                "block_generation_ms,block_edits_ms,block_readback_ms,block_readback_bytes,gpu_mesh_ms,"
                "first_draw_count,mesh_latency_avg_ms,mesh_latency_max_ms\n";
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const auto& r = rows_[i];
            const auto& t = ticks[i];
            if (!frequency_ || t[0] > t[1] || t[1] > t[2]) throw DxException(L"Invalid benchmark timestamps");
            file << width << ',' << height << ',' << 4*radius_*radius_ << ',' << names[r.scene] << ','
                 << phases[static_cast<int>(r.phase)] << ',' << r.index << ',' << r.frameMs << ','
                 << r.generationMs << ',' << r.meshMs << ',' << r.uploadMs << ',' << r.latencyMs << ','
                 << r.bytes << ',' << r.quads << ',' << r.rebuilt << ',' << r.chunks << ',' << r.draws << ','
                 << mesher << ',' << r.cpuSubmitMs << ',' << (t[2]-t[0])*1000.0/frequency_ << ','
                 << (t[1]-t[0])*1000.0/frequency_ << ',' << r.localBytes
                 << ',' << r.gpuGeneration << ',' << r.generation.prepareMs << ',' << r.generation.generateMs
                 << ',' << r.generation.editMs << ',' << r.generation.transferMs << ',' << r.generation.readbackBytes
                 << ',' << r.gpuMeshMs << ',' << r.firstDraw.count << ',' << r.firstDraw.Mean()
                 << ',' << r.firstDraw.maxMs << '\n';
        }
        file.close();
    }
}
