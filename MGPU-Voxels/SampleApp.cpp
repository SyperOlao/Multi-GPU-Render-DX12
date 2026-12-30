#include "SampleApp.h"
#include "App/BuildDemoScene.h"
#include "App/WorldDialog.h"
#include "GDeviceFactory.h"
#include "Modules/Voxels/VoxelModule.h"
#include <algorithm>
#include <filesystem>
#include <windowsx.h>
#include "Window.h"

namespace Common {
    namespace {
        const wchar_t* TerrainViewName(DebugView view) {
            switch (view) {
                case DebugView::Height: return L"Height";
                case DebugView::Temperature: return L"Temperature";
                case DebugView::Humidity: return L"Humidity";
                case DebugView::Biome: return L"Biome";
                default: return L"Maps";
            }
        }
    }

    SampleApp::SampleApp(HINSTANCE instance, VoxelOptions options)
        : D3DApp(instance), options_(options) {
        mainWindowCaption = L"MGPU-Voxels [HD " + std::to_wstring(Voxels::TileSide) + L"]";
    }

    SampleApp::~SampleApp() {
        // WM_CLOSE normally drains the writer while the user can still retry.
        if (ready_ && save_) save_->Flush(voxels_->Terrain(),voxels_->Viewpoint(scene_,*save_));
        ready_ = false;
        voxels_ = nullptr;
        if (graphics_)
            D3DApp::Flush();
        profiler_.reset();
        camera.reset();
        if (assets_)
            modules_.DetachAll(scene_, *assets_);
    }

    bool SampleApp::Initialize() {
        // CLion and Explorer can start the same executable in different directories.
        // The build puts both common engine assets and block atlases next to the executable.
        namespace fs = std::filesystem;
        if (!fs::exists(L"Data/Textures/Blocks/terrain.png") || !fs::exists(L"Data/Textures/skymap.dds")) {
            std::wstring path(32768, L'\0');
            const auto length = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
            if (length && length < path.size()) {
                path.resize(length);
                fs::current_path(fs::path(path).parent_path());
            }
        }
        if (!options_.config.stage6) {
            const auto requested=options_.config;
            const auto root=Voxels::WorldSave::DefaultRoot();
            try {
                save_=std::make_unique<Voxels::WorldSave>(root,requested,options_.resume);
            } catch (const std::exception& e) {
                const auto message=AnsiToWString(e.what())+L"\n\n"+root.wstring()+
                    L"\n\nNo world was overwritten. Check the files or select a different --seed and --slot.";
                MessageBoxW(nullptr,message.c_str(),L"MGPU-Voxels - cannot open save",MB_OK | MB_ICONERROR);
                return false;
            }
            options_.config=save_->Config();
            if (options_.overrideWeather) options_.config.weather.mode=requested.weather.mode;
            if (options_.disableFalls) options_.config.weather.waterfalls=false;
        }
        if (!D3DApp::Initialize())
            return false;
        auto device = GDeviceFactory::GetDevice();
        graphics_ = device->GetCommandQueue(GQueueType::Graphics);
        if (options_.benchmarkRadius)
            benchmark_ = std::make_unique<VoxelBenchmark>(options_.benchmarkRadius, graphics_->GetD3D12CommandQueue().Get());
        assets_ = std::make_unique<VoxelAssets>(device);
        assets_->LoadStartupTextures();

        auto cmd = graphics_->GetCommandList();
        assets_->RecordStartupModels(cmd, options_.config.stage6);
        renderer_.Initialize(device, cmd, *MainWindow, *assets_);
        voxels_ = &BuildDemoScene(modules_, AspectRatio(), benchmark_ ? options_.benchmarkRadius : 1, options_.config);
        voxels_->SetMeshingMode(options_.mode);
        if (options_.gpu) voxels_->ToggleGpuMeshing();
        modules_.AttachAll(scene_, *assets_);
        camera = scene_.ActiveCamera();
        if (save_) voxels_->Restore(scene_,options_.config,*save_);
        auto uploads = assets_->RecordUploads(cmd);
        const auto fence = graphics_->ExecuteCommandList(cmd);
        assets_->MarkSubmitted(std::move(uploads), fence);
        graphics_->WaitForFenceValue(fence);
        assets_->PublishCompletedUploads(*graphics_);
        assets_->FinishStartup();
        frames_.Initialize(device, assets_->MaterialCapacity());
#ifdef VOXEL_PROFILER
        if (!benchmark_) {
            voxels_->TakeTimings(); // Exclude the startup load.
            profiler_ = Profiling::CreateProfiler(graphics_->GetD3D12CommandQueue().Get(), graphics_->GetFence().Get(),
                                                  globalCountFrameResources, GetSRGBFormat(BackBufferFormat));
        }
#endif
        ready_ = true;
        Save(true);
        return true;
    }

    void SampleApp::Save(bool force) {
        if (save_) save_->Update(voxels_->Terrain(),voxels_->Viewpoint(scene_,*save_),force);
    }

    std::wstring SampleApp::SaveStatus() const {
        if (!save_) return {};
        auto status=L"    Slot "+std::to_wstring(options_.config.slot);
        if (!save_->Error().empty()) return status+L"    SAVE ERROR - F12 retry";
        if (save_->Busy()) return status+L"    Saving";
        return status+(save_->Dirty() ? L"    * F12 Save" : L"    Saved");
    }

    bool SampleApp::FlushSave(HWND owner,bool closing) {
        while (save_ && !save_->Flush(voxels_->Terrain(),voxels_->Viewpoint(scene_,*save_))) {
            const auto message=save_->Error()+(closing
                ? "\n\nYes - retry. No - quit without saving. Cancel - keep playing."
                : "\n\nRetry or cancel. Your edits are still in memory.");
            const auto answer=MessageBoxA(owner,message.c_str(),"MGPU-Voxels - save failed",
                MB_ICONWARNING | (closing ? MB_YESNOCANCEL | MB_DEFBUTTON3 : MB_RETRYCANCEL));
            if (closing && answer==IDNO) { save_.reset(); return true; }
            if (answer!=IDYES && answer!=IDRETRY) return false;
        }
        return true;
    }

    void SampleApp::ChangeWorld(HWND owner) {
        auto config=options_.config;
        bool streaming = voxels_->Streaming();
        if (!EditWorldConfig(owner,config,streaming)) return;
        const bool changedRadii = !config.view.SameRadii(options_.config.view);
        const bool changedStreaming = streaming != voxels_->Streaming();
        try {
            if (config.SaveKey()==options_.config.SaveKey()) voxels_->OpenWorld(config);
            else {
                // Validate the target before leaving the current world.
                auto next=std::make_unique<Voxels::WorldSave>(Voxels::WorldSave::DefaultRoot(),config,false);
                if (!FlushSave(owner,false)) return;
                const auto& previous=options_.config;
                // An unchanged control inherits the destination world's saved value.
                if (!changedRadii) config.view=next->Config().view;
                const auto& sky=previous.weather;
                if (config.weather.mode==sky.mode && config.weather.intensity==sky.intensity &&
                    config.weather.windAngle==sky.windAngle && config.weather.windSpeed==sky.windSpeed &&
                    config.weather.waterfalls==sky.waterfalls) config.weather=next->Config().weather;
                voxels_->Restore(scene_,config,*next);
                save_=std::move(next);
            }
            if (changedStreaming || changedRadii) voxels_->SetStreaming(streaming);
            options_.config=config;
            Save(true);
        } catch (const std::exception& e) {
            MessageBoxA(owner,e.what(),"MGPU-Voxels - cannot open world",MB_OK | MB_ICONERROR);
        }
    }

    void SampleApp::ChangeDistance(int step) {
        if (options_.config.stage6) return;
        auto& view = options_.config.view;
        const int radius = std::clamp(view.radiusXZ + step, 0, view.MaxRadiusXZ);
        if (radius != view.radiusXZ) {
            view.radiusXZ = radius;
            voxels_->OpenWorld(options_.config);
        }
        voxels_->SetStreaming(true);
    }

    std::wstring SampleApp::DistanceStatus() const {
        if (options_.config.stage6) return L"    Stage 6";
        const auto& view = options_.config.view;
        return std::wstring(L"    F1 World    F9 ") + (voxels_->Streaming() ? L"ON" : L"OFF") +
               L"    [-/+] XZ " + std::to_wstring(view.radiusXZ) + L"/" +
               std::to_wstring(view.MaxRadiusXZ) + L"  Y " + std::to_wstring(view.radiusY);
    }

    bool SampleApp::CanRender() const {
        return ready_ && !isResizing && !isMinimized && MainWindow->GetClientWidth() > 0 &&
               MainWindow->GetClientHeight() > 0;
    }

    void SampleApp::CalculateFrameStats() {
        ++frameCount;
        const float elapsed = timer.TotalTime() - timeElapsed;
        if (elapsed < 1.0f) return;
        const auto fps = static_cast<float>(frameCount) / elapsed;
        MainWindow->SetWindowTitle(mainWindowCaption + L"    " + AnsiToWString(voxels_->MesherName()) +
                                   DistanceStatus() +
                                   L"    Seed " + std::to_wstring(options_.config.world.seed) +
                                   SaveStatus() +
                                   (voxels_->HasBiomeMaps() ? std::wstring(L"    [M] ") + TerrainViewName(debug_.view) : L"") +
                                   (debug_.view >= DebugView::Height ? voxels_->SurfaceStatus(scene_) : L"") +
                                   L"    [B] " + Voxels::Definition(voxels_->SelectedBlock()).name +
                                   L"    fps: " + std::to_wstring(fps) +
                                   L"    mspf: " + std::to_wstring(1000.0f / fps));
        frameCount = 0;
        timeElapsed = timer.TotalTime();
    }

    void SampleApp::OnResize() {
        if (profiler_) profiler_->ResetClock();
        pickCamera_.reset();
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
        if (!CanRender()) {
            if (profiler_) profiler_->ResetClock();
            return;
        }
        auto* metrics = profiler_ ? profiler_->BeginFrame() : nullptr;
        assets_->BeginMetrics(metrics);
        voxels_->BeginMetrics(metrics);
        // Retire finished transfers before using the upload backlog to throttle new work.
        assets_->PublishCompletedUploads(*graphics_);
        if (benchmark_) benchmark_->Begin(*voxels_);
        // Apply this frame's camera input before choosing the streaming window.
        scene_.UpdateObjects();
        modules_.UpdateAll(scene_, *assets_, benchmark_ ? 0.0f : timer.DeltaTime());
        camera = scene_.ActiveCamera();
        if (!camera) {
            pickCamera_.reset();
            return;
        }
        auto snapshot = scene_.BuildRenderScene();
        Save();
        if (!benchmark_) voxels_->PrepareWeather(snapshot,timer.DeltaTime());
        if (benchmark_) benchmark_->SetCamera(*snapshot.camera);
        if (profiler_) profiler_->BeforeAcquire();
        auto &frame = frames_.Acquire(*graphics_);
        if (profiler_) profiler_->AfterAcquire();
        // Acquire can wait for a fence that also completes a mesh upload.
        assets_->PublishCompletedUploads(*graphics_);
        if (debug_.view >= DebugView::Height && !voxels_->HasBiomeMaps()) debug_.view = DebugView::None;
        renderer_.PrepareFrame(frame, snapshot, *assets_, timer, debug_);
        pickCamera_ = snapshot.camera;
        prepared_ = &frame;
    }

    void SampleApp::Draw(const GameTimer &) {
        if (!prepared_ || !CanRender()) {
            prepared_ = nullptr;
            return;
        }
        auto cmd = graphics_->GetCommandList();
        // Workers run during frame acquisition and scene preparation. Collect once per frame.
        voxels_->CollectMeshes(*assets_);
        auto* probe = profiler_ ? profiler_->BeginCommands(cmd->GetGraphicsCommandList().Get(),
            MainWindow->GetClientWidth(), MainWindow->GetClientHeight()) : nullptr;
        if (benchmark_) probe = benchmark_->BeginCommands(cmd->GetGraphicsCommandList().Get());
        const auto uploadStart = std::chrono::steady_clock::now();
        auto uploads = assets_->RecordUploads(cmd);
        const std::chrono::duration<double, std::milli> uploadTime =
            std::chrono::steady_clock::now() - uploadStart;
        std::size_t bytes = 0;
        for (const auto& upload : uploads)
            bytes += upload.bytes;
        renderer_.RecordFrame(cmd, *prepared_, *assets_, *MainWindow, debug_, probe);
        const auto fence = graphics_->ExecuteCommandList(cmd);
        frames_.MarkSubmitted(*prepared_, fence);
        if (benchmark_) benchmark_->Submitted();
        assets_->MarkSubmitted(std::move(uploads), fence);
        if (profiler_) voxels_->SampleQueues();
        if (profiler_) profiler_->BeforePresent();
        MainWindow->Present();
        if (profiler_) {
            const auto stats = voxels_->TakeTimings();
            profiler_->EndFrame(fence, {stats.generationMs, stats.meshMs, uploadTime.count(), bytes,
                                        prepared_->mainQuads, stats.rebuilt, prepared_->mainChunks, prepared_->voxelDraws});
        }
        if (benchmark_ && benchmark_->End(*voxels_, assets_->Idle() && voxels_->Idle(), *prepared_,
                                           uploadTime.count(), bytes)) {
            graphics_->WaitForFenceValue(fence);
            benchmark_->Save(MainWindow->GetClientWidth(), MainWindow->GetClientHeight(), voxels_->MesherName());
            PostMessageW(MainWindow->GetWindowHandle(), WM_CLOSE, 0, 0);
        }
        prepared_ = nullptr;
    }

    LRESULT SampleApp::MsgProc(const HWND hwnd, const UINT msg, const WPARAM wParam, const LPARAM lParam) {
        // Windows normally delivers F10 as a system key. Leave Alt shortcuts alone.
        if (profiler_ && (wParam == VK_F11 || wParam == VK_F10) && !(lParam & (1 << 29))) {
            if (msg == WM_KEYUP || msg == WM_SYSKEYUP) return 0;
            if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
                if (!(lParam & (1 << 30))) {
                    if (wParam == VK_F11) profiler_->ToggleOverlay();
                    else profiler_->ToggleRecording();
                }
                return 0;
            }
        }
        switch (msg) {
            case WM_CLOSE:
                if (ready_ && save_) {
                    if (!FlushSave(hwnd,true)) return 0;
                    save_.reset();
                }
                break;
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
            case WM_LBUTTONDOWN:
            case WM_MBUTTONDOWN: {
                const int x = GET_X_LPARAM(lParam);
                const int y = GET_Y_LPARAM(lParam);

                const bool place = msg == WM_MBUTTONDOWN;

                if (place)
                    mouse.OnMiddlePressed(x, y);
                else
                    mouse.OnLeftPressed(x, y);

                if (!benchmark_ && CanRender() && voxels_ && pickCamera_) {
                    voxels_->EditAt(
                        scene_,
                        *pickCamera_,
                        x,
                        y,
                        MainWindow->GetClientWidth(),
                        MainWindow->GetClientHeight(),
                        place, (wParam & MK_CONTROL) != 0
                    );
                }

                return 0;
            }

            case WM_RBUTTONDOWN: {
                const int x = GET_X_LPARAM(lParam);
                const int y = GET_Y_LPARAM(lParam);

                mouse.OnRightPressed(x, y);
                return 0;
            }

            case WM_LBUTTONUP: {
                const int x = GET_X_LPARAM(lParam);
                const int y = GET_Y_LPARAM(lParam);

                mouse.OnLeftReleased(x, y);
                return 0;
            }

            case WM_RBUTTONUP: {
                const int x = GET_X_LPARAM(lParam);
                const int y = GET_Y_LPARAM(lParam);

                mouse.OnRightReleased(x, y);
                return 0;
            }

            case WM_MBUTTONUP: {
                const int x = GET_X_LPARAM(lParam);
                const int y = GET_Y_LPARAM(lParam);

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
                if (benchmark_) return 0;
                const bool repeat = (lParam & 0x40000000) != 0;
                const bool worldDialog = !options_.config.stage6 &&
                    (key == VK_F1 || (key == VK_F8 && (GetKeyState(VK_CONTROL) & 0x8000)));
                if (!repeat && ready_ && voxels_ && (key == 'B' || worldDialog)) {
                    // A modal dialog runs its own message loop. Exclude that time from camera movement.
                    timer.Stop();
                    // Releases while the dialog is focused go to its controls.
                    keyboard = KeyboardDevice{};
                    mouse = Mousepad{};
                    if (key == 'B') {
                        voxels_->SelectBlock(ChooseBlock(hwnd, voxels_->SelectedBlock(), assets_->BlockIcons()));
                    } else if (key == VK_F1) {
                        ChangeWorld(hwnd);
                    } else if (MessageBoxW(hwnd, L"Reset all saved and unsaved edits in this world, including unloaded chunks?",
                                           L"MGPU-Voxels", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) == IDYES) {
                        voxels_->ResetEdits();
                        Save(true);
                    }
                    timer.Start();
                    pickCamera_.reset();
                    if (profiler_) profiler_->ResetClock();
                    return 0;
                }
                if (!repeat || keyboard.IsKeysAutoRepeat())
                    keyboard.OnKeyPressed(key);
                if (!repeat && key == VK_F2)
                    debug_.view = debug_.view >= DebugView::Height ? DebugView::ShadowMap :
                        static_cast<DebugView>((static_cast<int>(debug_.view) + 1) % 3);
                if (!repeat && key == VK_F3)
                    debug_.showVoxelGrid = !debug_.showVoxelGrid;
                if (!repeat && ready_ && voxels_) {
                    if (key >= '1' && key <= '9' && static_cast<unsigned>(key - '1') < Voxels::PlaceableBlocks.size())
                        voxels_->SelectBlock(Voxels::PlaceableBlocks[key - '1']);
                    switch (key) {
                        case 'M':
                            if (voxels_->HasBiomeMaps())
                                debug_.view = debug_.view < DebugView::Height ? DebugView::Height :
                                    debug_.view == DebugView::Biome ? DebugView::None :
                                    static_cast<DebugView>(static_cast<int>(debug_.view)+1);
                            break;
                        case 'G': voxels_->ToggleGpuMeshing(); break;
                        case VK_F4: voxels_->ToggleMeshingMode(); break;
                        case VK_F5: Save(true); voxels_->Fill(ChunkPattern::Full); break;
                        case VK_F6: Save(true); voxels_->Fill(ChunkPattern::Random); break;
                        case VK_F7: Save(true); voxels_->Fill(ChunkPattern::Checkerboard); break;
                        case VK_F8: voxels_->Fill(ChunkPattern::Terrain); break;
                        case VK_F9: voxels_->SetStreaming(!voxels_->Streaming()); break;
                        case VK_OEM_PLUS:
                        case VK_ADD: ChangeDistance(1); break;
                        case VK_OEM_MINUS:
                        case VK_SUBTRACT: ChangeDistance(-1); break;
                        case VK_F12:
                            if (save_ && !save_->Error().empty()) {
                                timer.Stop();
                                FlushSave(hwnd,false);
                                timer.Start();
                            } else Save(true);
                            break;
                        default: break;
                    }
                }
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
