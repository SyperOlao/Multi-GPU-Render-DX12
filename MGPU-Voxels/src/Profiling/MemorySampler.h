#pragma once
#include "ProfileData.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <psapi.h>

namespace Profiling {
    class MemorySampler {
    public:
        const MemorySample& Read(ID3D12Device* device, TimePoint now) {
            if (now < next_) return sample_;
            next_ = now + std::chrono::milliseconds(250);
            if (!initialized_) {
                initialized_ = true;
                Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
                if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
                    factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter_));
            }
            sample_ = {};
            PROCESS_MEMORY_COUNTERS_EX process{};
            if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process),
                                     sizeof(process))) {
                sample_.workingSet = process.WorkingSetSize;
                sample_.privateBytes = process.PrivateUsage;
            }
            if (adapter_) {
                DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                if (SUCCEEDED(adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                    sample_.local = info.CurrentUsage;
                    sample_.localBudget = info.Budget;
                }
                if (SUCCEEDED(adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &info))) {
                    sample_.nonLocal = info.CurrentUsage;
                    sample_.nonLocalBudget = info.Budget;
                }
            }
            return sample_;
        }
    private:
        bool initialized_ = false;
        Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
        TimePoint next_{};
        MemorySample sample_;
    };
}
