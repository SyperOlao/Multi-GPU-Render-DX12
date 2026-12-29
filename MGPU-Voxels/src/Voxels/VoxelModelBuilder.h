//
// Created by SyperOlao on 14.12.2026.
//


#pragma once
#include <memory>
#include "Profiling/FrameMetrics.h"

#ifndef MGPU_VOXELS_VOXELMODELBUILDER_H
#define MGPU_VOXELS_VOXELMODELBUILDER_H
#include <GModel.h>
#include "GeometryGenerator.h"
namespace Voxels {
    class VoxelModelBuilder {
public:
        static std::shared_ptr<GModel> Upload(
            GeometryGenerator::MeshData&& data,
            const std::shared_ptr<PEPEngine::Graphics::GCommandList>& cmdList,
            Profiling::UploadMetrics* metrics = nullptr);
    };
}



#endif //MGPU_VOXELS_VOXELMODELBUILDER_H
