#include "FrameResource.h"


namespace Common {
    FrameResource::FrameResource(const std::shared_ptr<GDevice>& device, UINT materialCount) {
        passBuffer = std::make_shared<ConstantUploadBuffer<PassConstants>>(device, 2, L"Camera and shadow");
        ssaoBuffer = std::make_shared<ConstantUploadBuffer<SsaoConstants>>(device, 1, L"SSAO");
        materialBuffer =
            std::make_shared<StructuredUploadBuffer<MaterialConstants>>(device, materialCount, L"Materials");
        EnsureObjectCapacity(device, 1);
        columnBuffer = std::make_shared<ConstantUploadBuffer<ColumnMap>>(device, 1, L"Terrain maps");
        columnBuffer->CopyData(0, {});
    }

    FrameResource::~FrameResource() = default;

    void FrameResource::EnsureObjectCapacity(const std::shared_ptr<GDevice>& device, UINT count) {
        if (showColumns && columnBuffer->GetElementCount() < count)
            columnBuffer = std::make_shared<ConstantUploadBuffer<ColumnMap>>(device, count, L"Terrain maps");
        if (objectBuffer && objectBuffer->GetElementCount() >= count)
            return;
        // A newly visible strip arrives in small batches. Leave room for the
        // rest of it instead of reallocating each frame slot on every batch.
        const UINT capacity=count==1 ? 1 : (count+63u)&~63u;
        objectBuffer = std::make_shared<ConstantUploadBuffer<ObjectConstants>>(device, capacity, L"Objects");
    }
}
