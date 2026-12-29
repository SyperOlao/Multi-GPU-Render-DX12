//
// Created by SyperOlao on 14.12.2026.
//

#include "VoxelModelBuilder.h"

#include "NativeModel.h"

namespace Voxels {
    std::shared_ptr<GModel> VoxelModelBuilder::Upload(
        GeometryGenerator::MeshData&& data,
        const std::shared_ptr<PEPEngine::Graphics::GCommandList>& cmdList, Profiling::UploadMetrics* metrics) {
        if (data.Indices32.empty()) return nullptr;
        using Clock = std::chrono::steady_clock;
        auto start = metrics ? Clock::now() : Clock::time_point{};

        // NativeMesh has a copying range constructor. Start with empty ranges and
        // hand over the buffers from the finished job instead of copying each vertex.
        auto mesh = std::make_shared<NativeMesh>(data.Vertices.data(), 0, data.Indices32.data(), 0,
                                                 D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        mesh->GetVertexes() = std::move(data.Vertices);
        mesh->GetIndexes() = std::move(data.Indices32);

        auto model = std::make_shared<NativeModel>(L"chunk");
        model->AddMesh(mesh);
        if (metrics) {
            const auto now = Clock::now();
            metrics->packMs += Profiling::ElapsedMs(start, now);
            start = now;
        }
        auto gpu = std::make_shared<GModel>(model, cmdList);
        if (metrics) metrics->buffersMs += Profiling::ElapsedMs(start, Clock::now());
        return gpu;
    }
}
