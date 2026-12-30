#include "Overlay.h"
#include <imgui.h>
#include <backends/imgui_impl_dx12.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <string>

namespace Profiling {
namespace {
    // All colors below are linear because the output RTV is sRGB.
    constexpr auto Ink = IM_COL32(1, 2, 4, 246);
    constexpr auto Edge = IM_COL32(12, 17, 26, 255);
    constexpr auto Text = IM_COL32(209, 222, 243, 255);
    constexpr auto Muted = IM_COL32(82, 105, 139, 255);
    constexpr auto Mint = IM_COL32(22, 210, 149, 255);
    constexpr auto Blue = IM_COL32(39, 130, 255, 255);
    constexpr auto Amber = IM_COL32(255, 136, 30, 255);
    constexpr auto Red = IM_COL32(255, 46, 49, 255);

    struct Panel {
        ImDrawList* draw;
        float scale;
        ImVec2 Point(float x, float y) const { return {(14 + x) * scale, (14 + y) * scale}; }
        void Box(float x, float y, float w, float h, ImU32 color, float r = 0) const {
            draw->AddRectFilled(Point(x, y), Point(x + w, y + h), color, r * scale);
        }
        void Label(float x, float y, const char* text, ImU32 color = Text, bool right = false,
                   float size = 15) const {
            ImFont* font = ImGui::GetFont();
            const auto pixels = size * scale;
            auto p = Point(x, y);
            if (right) p.x -= font->CalcTextSizeA(pixels, FLT_MAX, 0, text).x;
            draw->AddText(font, pixels, p, color, text);
        }
        void Row(float y, const char* name, double value, double total, ImU32 accent) const {
            char label[32];
            std::snprintf(label, sizeof(label), "%.3f", value);
            Label(16, y, name);
            Label(336, y, label, Text, true);
            Box(151, y + 6, 116, 5, Edge, 2);
            if (total > 0 && value > 0)
                Box(151, y + 6, 116 * static_cast<float>(std::min(1.0, value / total)), 5, accent, 2);
        }

        void Graph(const History& history, const Summary& data) const {
            Box(16, 79, 320, 49, IM_COL32(0, 1, 2, 255), 4);
            const double range = std::max(1.0, std::max(data.frameMs * 1.8, data.p99Ms * 1.2));
            const auto& frames = history.Frames();
            ImVec2 last;
            bool connected = false;
            for (unsigned i = 0; i < frames.size(); ++i) {
                const auto t = frames[i].frameMs;
                const float x = 333 - (frames.size() - i - 1) * (314.f / (History::Capacity - 1));
                auto p = Point(x, 125 - 43 * static_cast<float>(std::min(1.0, t / range)));
                if (connected && t > 0) draw->AddLine(last, p, Mint, 1.5f * scale);
                if (t > range) draw->AddCircleFilled(p, 2 * scale, Amber);
                last = p;
                connected = t > 0;
            }
        }

        void Paint(const History& history, bool recording, bool csvFailed) const {
            const auto summary = history.Summarize();
            const auto& frames = history.Frames();
            char buf[96];
            Box(0, 0, 352, 732, Ink, 10);
            draw->AddRect(Point(0, 0), Point(352, 732), Edge, 10 * scale);
            Label(16, 12, "VOXELS    /    FRAME PROFILER", Mint, false, 13);
            if (recording) {
                draw->AddCircleFilled(Point(278, 19), 3.5f * scale, Red);
                Label(336, 11, "REC CSV", Red, true, 13);
            } else {
                std::snprintf(buf, sizeof(buf), "%zu frames", frames.size());
                Label(336, 12, buf, Muted, true, 13);
            }
            if (summary.frameMs > 0) {
                std::snprintf(buf, sizeof(buf), "%.0f FPS", 1000 / summary.frameMs);
                Label(16, 35, buf, Text, false, 25);
                std::snprintf(buf, sizeof(buf), "%.2f ms", summary.frameMs);
                Label(336, 32, buf, Text, true, 18);
                std::snprintf(buf, sizeof(buf), "P99   %.2f ms", summary.p99Ms);
                Label(336, 54, buf, Muted, true, 14);
            } else Label(16, 40, "Waiting for frames...", Muted);
            Graph(history, summary);

            const auto gpu = std::accumulate(summary.gpu.begin(), summary.gpu.end(), 0.0);
            Label(16, 142, "GPU    /    GRAPHICS", Mint, false, 13);
            std::snprintf(buf, sizeof(buf), "%.3f ms", gpu);
            Label(336, 140, summary.gpuSamples ? buf : "No timestamps", Mint, true);
            constexpr const char* names[]{"Uploads", "Shadows", "Normals", "SSAO + blur", "Main pass", "Output"};
            static_assert(std::size(names) == PassCount);
            for (unsigned i = 0; i < PassCount; ++i) {
                const float y = 165.f + 20 * i;
                if (summary.gpuSamples) Row(y, names[i], summary.gpu[i], gpu, Mint);
                else Label(16, y, names[i], Muted);
            }

            Box(16, 292, 320, 1, Edge);
            const auto cpu = summary.updateMs + summary.acquireMs + summary.prepareMs
                           + summary.recordSubmitMs + summary.presentMs;
            Label(16, 303, "CPU    /    MAIN THREAD", Blue, false, 13);
            std::snprintf(buf, sizeof(buf), "%.3f ms", cpu);
            Label(336, 301, buf, Blue, true);
            Row(326, "Update", summary.updateMs, cpu, Blue);
            Row(346, "Acquire / wait", summary.acquireMs, cpu, Amber);
            Row(366, "Prepare", summary.prepareMs, cpu, Blue);
            Row(386, "Record + submit", summary.recordSubmitMs, cpu, Blue);
            Row(406, "Present", summary.presentMs, cpu, Amber);
            Box(16, 434, 320, 1, Edge);
            Label(16, 445, "VOXELS    /    GEOMETRY", Muted, false, 13);
            if (!frames.empty()) {
                const auto& w = frames.back().work;
                std::snprintf(buf, sizeof(buf), "%u chunks     %llu quads     %u voxel draws",
                              w.mainChunks, w.quads, w.voxelDraws);
                Label(16, 465, buf);
            }
            if (const auto& edit = history.LastChange()) {
                const auto& w = edit->work;
                std::snprintf(buf, sizeof(buf), "Gen %.2f    Mesh %.2f    Upload %.2f ms",
                              w.generationMs, w.meshMs, w.uploadMs);
                Label(16, 488, buf, Text, false, 14);
                std::snprintf(buf, sizeof(buf), "Last change    %u rebuilt    %.1f KiB",
                              w.rebuilt, w.uploadBytes / 1024.0);
                Label(16, 509, buf, Muted, false, 14);
                if (edit->frameMs > 0) {
                    std::snprintf(buf, sizeof(buf), "%.2f ms", edit->frameMs);
                    Label(336, 509, buf, Amber, true, 14);
                }
            } else {
                Label(16, 493, "No chunk changes recorded", Muted, false, 14);
            }
            Box(16, 534, 320, 1, Edge);
            if (!frames.empty()) {
                const auto& m = frames.back().metrics;
                const auto& p = m.workers;
                const auto& u = m.uploads;
                Label(16, 544, "CHUNK QUEUES", Mint, false, 13);
                std::snprintf(buf, sizeof(buf), "%s    %u resident    %u dirty",
                              m.gpuMeshing ? "GPU" : p.count ? "CPU pool" : "CPU sync", m.resident, m.dirtyAfter);
                Label(336, 544, buf, Text, true, 14);
                if (p.count) {
                    double busy = 0, capacity = 0;
                    for (const auto& f : frames) {
                        busy += f.metrics.workers.busyMs;
                        capacity += f.metrics.workers.intervalMs * f.metrics.workers.count;
                    }
                    std::snprintf(buf, sizeof(buf), "%u queued   %u/%u busy   %u ready   avg %.1f%%",
                                  p.queued, p.active, p.count, p.ready, capacity > 0 ? 100 * busy / capacity : 0);
                    Label(16, 565, buf, Text, false, 14);
                } else Label(16, 565, "Meshing on main thread", Muted, false, 14);
                std::snprintf(buf, sizeof(buf), "Uploads   %u pending   %u in flight   %.1f KiB",
                              u.pending, u.inFlight, u.inFlightBytes / 1024.);
                Label(16, 585, buf, Text, false, 14);
                if (const auto& g = m.generation; g.pending || g.inFlight) {
                    std::snprintf(buf, sizeof(buf), "Terrain   %u pending   %u in flight%s",
                                  g.pending, g.inFlight, g.paused ? "   paused" : "");
                    Label(16, 605, buf, g.paused ? Amber : Mint, false, 14);
                } else if (const auto& l = history.LastDraw(); l.count) {
                    std::snprintf(buf, sizeof(buf), "First draw   %u   avg %.2f   max %.2f ms", l.count, l.Mean(), l.maxMs);
                    Label(16, 605, buf, Amber, false, 14);
                } else Label(16, 605, "Waiting for first mesh draw", Muted, false, 14);
                Box(16, 630, 320, 1, Edge);
                const auto& mem = frames.back().memory;
                constexpr double MiB = 1048576.;
                Label(16, 640, "MEMORY    /    MiB", Blue, false, 13);
                if (mem.workingSet) {
                    std::snprintf(buf, sizeof(buf), "Working set    %.0f", *mem.workingSet / MiB);
                    Label(336, 640, buf, Text, true, 14);
                }
                if (mem.local && mem.localBudget) {
                    std::snprintf(buf, sizeof(buf), "GPU local    %.0f / %.0f", *mem.local / MiB, *mem.localBudget / MiB);
                    Label(16, 663, buf, Text, false, 14);
                } else Label(16, 663, "GPU local    n/a", Muted, false, 14);
                if (mem.nonLocal) {
                    std::snprintf(buf, sizeof(buf), "Non-local    %.0f", *mem.nonLocal / MiB);
                    Label(336, 663, buf, Text, true, 14);
                }
            }
            if (!frames.empty()) {
                const auto& m = frames.back().metrics;
                std::snprintf(buf,sizeof(buf),"Weather   %u particles   %.2f ms   %.0f KiB pool",
                              m.particles,m.weatherMs,m.weatherBytes/1024.);
                Label(16,684,buf,Mint,false,13);
            }
            Box(16, 702, 320, 1, Edge);
            Label(16, 709, "F11   Hide", Muted, false, 14);
            if (csvFailed) Label(336, 709, "CSV write failed", Red, true, 14);
            else Label(336, 709, recording ? "F10   Stop recording" : "F10   Record CSV", Text, true, 14);
        }
    };
}

bool Overlay::Initialize(ID3D12Device* device, ID3D12CommandQueue* queue, unsigned slots, DXGI_FORMAT format) {
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    desc.NumDescriptors = 1; // Only the font atlas in ImGui 1.91.
    desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap_)))) return false;
    auto* previous = ImGui::GetCurrentContext();
    IMGUI_CHECKVERSION();
    context_ = ImGui::CreateContext();
    ImGui::SetCurrentContext(context_);
    auto& io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoKeyboard;
    char windows[MAX_PATH]{};
    const auto length = GetWindowsDirectoryA(windows, MAX_PATH);
    if (length && length < MAX_PATH) {
        const auto font = std::string(windows) + "\\Fonts\\segoeui.ttf";
        if (GetFileAttributesA(font.c_str()) != INVALID_FILE_ATTRIBUTES)
            io.Fonts->AddFontFromFileTTF(font.c_str(), 16);
    }
    ImGui_ImplDX12_InitInfo info;
    info.Device = device;
    info.CommandQueue = queue;
    info.NumFramesInFlight = slots;
    info.RTVFormat = format;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.SrvDescriptorHeap = heap_.Get();
    info.LegacySingleSrvCpuDescriptor = heap_->GetCPUDescriptorHandleForHeapStart();
    info.LegacySingleSrvGpuDescriptor = heap_->GetGPUDescriptorHandleForHeapStart();
    const bool ready = ImGui_ImplDX12_Init(&info) && ImGui_ImplDX12_CreateDeviceObjects();
    ImGui::SetCurrentContext(previous);
    return ready;
}

Overlay::~Overlay() {
    if (!context_) return;
    auto* previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(context_);
    if (ImGui::GetIO().BackendRendererUserData) ImGui_ImplDX12_Shutdown();
    ImGui::DestroyContext(context_);
    ImGui::SetCurrentContext(previous == context_ ? nullptr : previous);
}

void Overlay::Draw(ID3D12GraphicsCommandList* list, const Sample& current, const History& history,
                   bool recording, bool csvFailed) {
    auto* previous = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(context_);
    auto& io = ImGui::GetIO();
    io.DisplaySize = {static_cast<float>(current.width), static_cast<float>(current.height)};
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();
    Panel panel{ImGui::GetForegroundDrawList(), std::min({1.f, current.width / 380.f, current.height / 760.f})};
    panel.Paint(history, recording, csvFailed);
    ImGui::Render();
    ID3D12DescriptorHeap* heaps[]{heap_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), list);
    ImGui::SetCurrentContext(previous);
}
}
