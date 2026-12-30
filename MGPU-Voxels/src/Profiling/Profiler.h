#pragma once
#include "RenderProbe.h"
#include "FrameMetrics.h"
#include <cstdint>
#include <memory>

struct ID3D12CommandQueue;
struct ID3D12Fence;
struct ID3D12GraphicsCommandList;

namespace Profiling {
    struct Workload {
        double generationMs, meshMs, uploadMs;
        std::uint64_t uploadBytes, quads;
        unsigned rebuilt, mainChunks, voxelDraws;
    };

    // Owned by the application, independent of the scene and engine wrappers.
    class Profiler : public GenerationProbe {
    public:
        virtual ~Profiler() = default;
        virtual void ToggleOverlay() = 0;
        virtual void ToggleRecording() = 0;
        virtual void ResetClock() = 0;

        virtual FrameMetrics* BeginFrame() = 0;
        virtual void BeforeAcquire() = 0;
        virtual void AfterAcquire() = 0;
        virtual bool TimingGpu() const = 0;
        virtual RenderProbe* BeginCommands(ID3D12GraphicsCommandList* list, ID3D12GraphicsCommandList* prologue,
                                           int width, int height) = 0;
        virtual void BeforePresent() = 0;
        virtual void EndFrame(std::uint64_t fenceValue, TimePoint presented, Workload workload) = 0;
    };

    std::unique_ptr<Profiler> CreateProfiler(ID3D12CommandQueue* queue, ID3D12Fence* fence,
                                             unsigned slots, unsigned rtvFormat);
}
