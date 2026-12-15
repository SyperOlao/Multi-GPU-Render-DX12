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
        frame.draws.clear();
        return frame;
    }

    void FrameRing::MarkSubmitted(FrameResource& frame, const UINT64 fence) {
        frame.fenceValue = fence;
    }
}