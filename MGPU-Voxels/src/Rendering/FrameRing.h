//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#include "../../FrameResource.h"
#include "GCommandQueue.h"
#include <array>
#include <deque>
#ifndef MGPU_VOXELS_FRAMERING_H
#define MGPU_VOXELS_FRAMERING_H

namespace Common {
    class FrameRing {
    public:
        void Initialize(const std::shared_ptr<GDevice>& device, UINT materialCount);
        FrameResource& Acquire(const GCommandQueue& queue);

        static void MarkSubmitted(FrameResource& frame, UINT64 fence);

    private:
        std::array<std::unique_ptr<FrameResource>, globalCountFrameResources> slots_;
        std::deque<std::shared_ptr<GModel>> retiredModels_;
        std::size_t next_ = 0;
    };
}


#endif //MGPU_VOXELS_FRAMERING_H
