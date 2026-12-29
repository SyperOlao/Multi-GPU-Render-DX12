#pragma once
#include "ProfileData.h"
#include <d3d12.h>
#include <wrl/client.h>

struct ImGuiContext;

namespace Profiling {
    class Overlay {
    public:
        bool Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, unsigned slots, DXGI_FORMAT format);
        ~Overlay();
        void Draw(ID3D12GraphicsCommandList* list, const Sample& current, const History& history,
                  bool recording, bool csvFailed);

    private:
        ImGuiContext* context_ = nullptr;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap_;
    };
}
