#include "SampleApp.h"
#include "App/BuildDemoScene.h"
#include "GDeviceFactory.h"
#include "Window.h"

namespace Common {
    SampleApp::SampleApp(HINSTANCE instance) : D3DApp(instance) {
    }

    SampleApp::~SampleApp() {
        if (graphics_)
            Flush();
        camera.reset();
        if (assets_)
            modules_.DetachAll(scene_, *assets_);
    }

    bool SampleApp::Initialize() {
        if (!D3DApp::Initialize())
            return false;
        auto device = GDeviceFactory::GetDevice();
        graphics_ = device->GetCommandQueue(GQueueType::Graphics);
        assets_ = std::make_unique<VoxelAssets>(device);
        assets_->LoadStartupTextures();

        auto cmd = graphics_->GetCommandList();
        assets_->RecordStartupModels(cmd);
        renderer_.Initialize(device, cmd, *MainWindow, *assets_);
        BuildDemoScene(modules_, AspectRatio());
        modules_.AttachAll(scene_, *assets_);
        camera = scene_.ActiveCamera();
        auto uploads = assets_->RecordUploads(cmd);
        const auto fence = graphics_->ExecuteCommandList(cmd);
        assets_->MarkSubmitted(std::move(uploads), fence);
        graphics_->WaitForFenceValue(fence);
        assets_->PublishCompletedUploads(*graphics_);
        assets_->FinishStartup();
        frames_.Initialize(device, assets_->MaterialCapacity());
        ready_ = true;
        return true;
    }

    bool SampleApp::CanRender() const {
        return ready_ && !isResizing && !isMinimized && MainWindow->GetClientWidth() > 0 &&
               MainWindow->GetClientHeight() > 0;
    }

    void SampleApp::OnResize() {
        prepared_ = nullptr;
        if (!MainWindow || MainWindow->GetClientWidth() <= 0 || MainWindow->GetClientHeight() <= 0)
            return;
        D3DApp::OnResize();
        if (!ready_)
            return;
        renderer_.Resize(*MainWindow);
        if (camera)
            camera->SetAspectRatio(AspectRatio());
    }

    void SampleApp::Update(const GameTimer &timer) {
        prepared_ = nullptr;
        if (!CanRender())
            return;
        assets_->PublishCompletedUploads(*graphics_);
        modules_.UpdateAll(scene_, *assets_, timer.DeltaTime());
        scene_.UpdateObjects();
        camera = scene_.ActiveCamera();
        if (!camera)
            return;
        const auto snapshot = scene_.BuildRenderScene();
        auto &frame = frames_.Acquire(*graphics_);
        renderer_.PrepareFrame(frame, snapshot, *assets_, timer, debug_);
        prepared_ = &frame;
    }

    void SampleApp::Draw(const GameTimer &) {
        if (!prepared_ || !CanRender()) {
            prepared_ = nullptr;
            return;
        }
        auto cmd = graphics_->GetCommandList();
        auto uploads = assets_->RecordUploads(cmd);
        renderer_.RecordFrame(cmd, *prepared_, *assets_, *MainWindow, debug_);
        const auto fence = graphics_->ExecuteCommandList(cmd);
        frames_.MarkSubmitted(*prepared_, fence);
        assets_->MarkSubmitted(std::move(uploads), fence);
        prepared_ = nullptr;
        MainWindow->Present();
    }

    LRESULT SampleApp::MsgProc(const HWND hwnd, const UINT msg, const WPARAM wParam, const LPARAM lParam) {
        switch (msg) {
            case WM_INPUT: {
                UINT dataSize = 0;
                GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &dataSize,
                                sizeof(RAWINPUTHEADER));
                // Need to populate data size first

                if (dataSize > 0) {
                    auto rawdata = std::make_unique<BYTE[]>(dataSize);
                    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, rawdata.get(), &dataSize,
                                        sizeof(RAWINPUTHEADER)) == dataSize) {
                        auto raw = reinterpret_cast<RAWINPUT *>(rawdata.get());
                        if (raw->header.dwType == RIM_TYPEMOUSE) {
                            mouse.OnMouseMoveRaw(raw->data.mouse.lLastX, raw->data.mouse.lLastY);
                        }
                    }
                }

                return DefWindowProc(hwnd, msg, wParam, lParam);
            }
            // Mouse Messages
            case WM_MOUSEMOVE: {
                int x = LOWORD(lParam);
                int y = HIWORD(lParam);
                mouse.OnMouseMove(x, y);
                return 0;
            }
            case WM_LBUTTONDOWN: {
                int x = LOWORD(lParam);
                int y = HIWORD(lParam);
                mouse.OnLeftPressed(x, y);
                return 0;
            }
            case WM_RBUTTONDOWN: {
                int x = LOWORD(lParam);
                int y = HIWORD(lParam);
                mouse.OnRightPressed(x, y);
                return 0;
            }
            case WM_MBUTTONDOWN: {
                int x = LOWORD(lParam);
                int y = HIWORD(lParam);
                mouse.OnMiddlePressed(x, y);
                return 0;
            }
            case WM_LBUTTONUP: {
                int x = LOWORD(lParam);
                int y = HIWORD(lParam);
                mouse.OnLeftReleased(x, y);
                return 0;
            }
            case WM_RBUTTONUP: {
                int x = LOWORD(lParam);
                int y = HIWORD(lParam);
                mouse.OnRightReleased(x, y);
                return 0;
            }
            case WM_MBUTTONUP: {
                int x = LOWORD(lParam);
                int y = HIWORD(lParam);
                mouse.OnMiddleReleased(x, y);
                return 0;
            }
            case WM_MOUSEWHEEL: {
                int x = LOWORD(lParam);
                int y = HIWORD(lParam);
                if (GET_WHEEL_DELTA_WPARAM(wParam) > 0) {
                    mouse.OnWheelUp(x, y);
                } else if (GET_WHEEL_DELTA_WPARAM(wParam) < 0) {
                    mouse.OnWheelDown(x, y);
                }
                return 0;
            }
            case WM_KEYUP: {
                unsigned char keycode = static_cast<unsigned char>(wParam);
                keyboard.OnKeyReleased(keycode);

                return 0;
            }
            case WM_KEYDOWN: {
                const auto key = static_cast<unsigned char>(wParam);
                const bool repeat = (lParam & 0x40000000) != 0;
                if (!repeat || keyboard.IsKeysAutoRepeat())
                    keyboard.OnKeyPressed(key);
                if (!repeat && key == VK_F2)
                    debug_.view = static_cast<DebugView>((static_cast<int>(debug_.view) + 1) % 3);
                if (!repeat && key == VK_F3)
                    debug_.showVoxelGrid = !debug_.showVoxelGrid;
                return 0;
            }
            case WM_CHAR: {
                unsigned char ch = static_cast<unsigned char>(wParam);
                if (keyboard.IsCharsAutoRepeat()) {
                    keyboard.OnChar(ch);
                } else {
                    const bool wasPressed = lParam & 0x40000000;
                    if (!wasPressed) {
                        keyboard.OnChar(ch);
                    }
                }
                return 0;
            }
        }

        return D3DApp::MsgProc(hwnd, msg, wParam, lParam);
    }
}
