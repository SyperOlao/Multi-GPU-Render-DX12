#pragma once
#include "d3dApp.h"
#include "Controllers/Camera/VoxelCameraController.h"
#include "FrameResource.h"
#include "App/VoxelBenchmark.h"
#include "App/VoxelOptions.h"
#include "Voxels/WorldSave.h"
#include "Profiling/Profiler.h"
#include "Scene/Scene.h"
#include "Scene/SceneModules.h"
#include "Rendering/VoxelRenderer.h"

namespace Common {
    class VoxelModule;

    class SampleApp final : public D3DApp {
    public:
        explicit SampleApp(HINSTANCE instance, VoxelOptions options = {});
        ~SampleApp() override;
        bool Initialize() override;

    private:
        LRESULT MsgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) override;
        void ResetInput(HWND hwnd);
        void OnResize() override;
        void CalculateFrameStats() override;
        void Update(const GameTimer& timer) override;
        void Draw(const GameTimer& timer) override;
        bool CanRender() const;
        void Save(bool force=false);
        bool FlushSave(HWND owner,bool closing);
        void ChangeWorld(HWND owner);
        void ChangeDistance(int step);
        std::wstring DistanceStatus() const;
        std::wstring SaveStatus() const;
        std::shared_ptr<GCommandQueue> graphics_;
        std::unique_ptr<VoxelAssets> assets_;
        Scene scene_;
        SceneModules modules_;
        VoxelModule* voxels_ = nullptr;
        std::optional<CameraView> pickCamera_;
        VoxelLookInput look_;
        VoxelRenderer renderer_;
        FrameRing frames_;
        Profiling::PresentRate rate_;
        FrameResource* prepared_ = nullptr;
        DebugOptions debug_;
        VoxelOptions options_;
        std::unique_ptr<Voxels::WorldSave> save_;
        std::unique_ptr<VoxelBenchmark> benchmark_;
        std::unique_ptr<Profiling::Profiler> profiler_;
        bool ready_ = false;
    };
}
