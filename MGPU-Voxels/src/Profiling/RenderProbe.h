#pragma once

struct ID3D12GraphicsCommandList;

namespace Profiling {
    // Keep the original six columns in place. Generation is a separate
    // submission on the same queue, before the contiguous graphics passes.
    enum class Pass { Uploads, Shadows, Normals, Ssao, Main, Output, ProfilerHud,
                      PresentBarrier, Resolve, Generation, Count };

    struct GenerationProbe {
        virtual void BeginGeneration(ID3D12GraphicsCommandList* list) = 0;
        virtual void EndGeneration(ID3D12GraphicsCommandList* list) = 0;
    protected:
        ~GenerationProbe() = default;
    };

    // Optional observer. The output target is still bound at Finish.
    struct RenderProbe {
        virtual void Start(Pass pass) = 0;
        virtual void Finish() = 0;
        virtual void AfterPresentBarrier() {}
    protected:
        ~RenderProbe() = default;
    };
}
