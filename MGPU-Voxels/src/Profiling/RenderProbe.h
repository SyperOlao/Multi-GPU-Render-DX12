#pragma once

namespace Profiling {
    enum class Pass { Uploads, Shadows, Normals, Ssao, Main, Output, Count };

    // Optional observer. The output target is still bound at Finish.
    struct RenderProbe {
        virtual void Start(Pass pass) = 0;
        virtual void Finish() = 0;
    protected:
        ~RenderProbe() = default;
    };
}
