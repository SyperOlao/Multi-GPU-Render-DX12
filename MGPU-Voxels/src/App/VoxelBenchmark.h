#pragma once
#include "Profiling/RenderProbe.h"
#include "Profiling/FrameMetrics.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <chrono>
#include <vector>

namespace Common {
    class VoxelModule;
    struct CameraView;
    struct FrameResource;

    // Fixed frame indices drive the camera. GPU completion, not a fixed delay, ends each edit.
    class VoxelBenchmark : private Profiling::RenderProbe {
    public:
        VoxelBenchmark(int radius, ID3D12CommandQueue* queue);
        Profiling::FrameMetrics* BeginMetrics() { metrics_={}; return &metrics_; }
        void Begin(VoxelModule& voxels);
        void SetCamera(CameraView& view) const;
        Profiling::RenderProbe* BeginCommands(ID3D12GraphicsCommandList* cmd);
        void Submitted();
        bool End(VoxelModule& voxels, bool idle, const FrameResource& frame,
                 double uploadMs, std::size_t bytes);
        void Save(int width, int height, const char* mesher) const;

    private:
        enum class Phase { Startup, Fill, Warmup, Motion, Edit };
        using Clock = std::chrono::steady_clock;
        struct Row {
            int scene;
            Phase phase;
            int index;
            double frameMs, generationMs, meshMs, uploadMs, latencyMs;
            std::size_t bytes, quads;
            unsigned rebuilt, chunks, draws;
            double cpuSubmitMs;
            UINT64 localBytes;
            bool gpuGeneration;
            Profiling::GenerationMetrics generation;
            double gpuMeshMs;
            Profiling::Latency firstDraw;
        };
        void Start(Profiling::Pass pass) override;
        void Finish() override;
        void AddReadbackPage();
        Microsoft::WRL::ComPtr<ID3D12Device> device_;
        Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
        Microsoft::WRL::ComPtr<ID3D12QueryHeap> queries_;
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> pages_;
        ID3D12GraphicsCommandList* commands_ = nullptr;
        UINT64 frequency_ = 0;
        Clock::time_point frameStart_;
        Profiling::FrameMetrics metrics_;
        double cpuSubmitMs_ = 0;
        std::vector<Row> rows_;
        int radius_;
        int scene_ = 0;
        int index_ = 0;
        Phase phase_ = Phase::Startup;
        bool started_ = false;
        Clock::time_point previous_, start_;
    };
}
