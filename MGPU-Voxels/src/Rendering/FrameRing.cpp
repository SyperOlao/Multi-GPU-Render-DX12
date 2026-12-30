//
// Created by SyperOlao on 15.12.2026.
//

#include "FrameRing.h"

namespace Common {
    void FrameRing::Initialize(const std::shared_ptr<GDevice>& device, UINT materialCount) {
        for (auto& slot : slots_)
            slot = std::make_unique<FrameResource>(device, materialCount);
    }

    FrameResource& FrameRing::Acquire(const GCommandQueue& queue) {
        auto& frame = *slots_[next_];
        next_ = (next_ + 1) % slots_.size();
        if (frame.fenceValue && !queue.IsFinish(frame.fenceValue))
            queue.WaitForFenceValue(frame.fenceValue);
        // After the fence, drop duplicate draw references immediately. A large
        // shrink can otherwise destroy thousands of vertex/index buffers at once.
        while (!frame.draws.empty()) {
            auto& draw = frame.draws.back();
            if (draw.layout == MeshLayout::VoxelQuads && draw.model.use_count() == 1)
                retiredModels_.push_back(std::move(draw.model));
            frame.draws.pop_back();
        }
        // Drain faster than the four new chunk meshes submitted per frame.
        constexpr unsigned releasesPerFrame = 8;
        for (unsigned i = 0; i < releasesPerFrame && !retiredModels_.empty(); ++i)
            retiredModels_.pop_front();
        return frame;
    }

    void FrameRing::MarkSubmitted(FrameResource& frame, const UINT64 fence) {
        frame.fenceValue = fence;
    }
}
