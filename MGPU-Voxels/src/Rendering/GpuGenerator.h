#pragma once
#include "Voxels/GenerationQueue.h"
#include "Profiling/RenderProbe.h"
#include <d3d12.h>
#include <wrl/client.h>

namespace Voxels {
    // One 4 KiB slice on the same direct queue as the mesher. Releasing
    // the final reference (including pending builds) recycles the slice.
    struct GpuBlocks {
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        UINT offset;
        UINT water = 0;
    };

    class GpuGenerator {
    public:
        static constexpr unsigned SpareSlices = 16;
        explicit GpuGenerator(ID3D12CommandQueue* graphics);
        ~GpuGenerator();
        // Append prepared jobs to one list and issue one fence per pump.
        void Record(GenerationQueue::Result prepared, Profiling::GenerationProbe* probe = nullptr);
        void Submit(Profiling::GenerationProbe* probe = nullptr);
        std::optional<GenerationQueue::Result> Pop();
        unsigned Outstanding() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
}
