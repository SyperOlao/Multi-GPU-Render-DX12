//
// Created by SyperOlao on 14.12.2026.
//

#include "VoxelModelBuilder.h"

#include "NativeModel.h"

namespace Voxels {
    std::shared_ptr<GModel> Voxels::VoxelModelBuilder::Upload(const GeometryGenerator::MeshData &data,
                                                              const std::shared_ptr<PEPEngine::Graphics::GCommandList> &
                                                              cmdList) {
        if (data.Indices32.empty()) return nullptr;

        const auto mesh = std::make_shared<NativeMesh>(
            data.Vertices.data(), data.Vertices.size(),
            data.Indices32.data(), data.Indices32.size(),
            D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST
        );

        auto model = std::make_shared<NativeModel>(L"chunk");
        model->AddMesh(mesh);
        return std::make_shared<GModel>(model, cmdList);
    }
}
