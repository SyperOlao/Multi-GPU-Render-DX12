#include "Overlay.h"
#include "ProfileLog.h"
#include "MemorySampler.h"
#include <pix3.h>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

namespace Profiling {
namespace {
    using Microsoft::WRL::ComPtr;
    using Clock = std::chrono::steady_clock;
    using Ms = std::chrono::duration<double, std::milli>;

    struct Slot {
        Sample sample;
        std::uint64_t fence = 0;
        // A stopped session still owns its last few GPU frames, even if a new file opens.
        std::shared_ptr<ProfileLog> csv;
        bool resolved = false;
    };

    class DxProfiler final : public Profiler, private RenderProbe {
    public:
        DxProfiler(ID3D12CommandQueue* queue, ID3D12Fence* fence, unsigned slots, DXGI_FORMAT format)
            : queue_(queue), fence_(fence), slots_(slots), format_(format) {
            queue_->GetDevice(IID_PPV_ARGS(&device_));
        }

        ~DxProfiler() override {
            // SampleApp drains its graphics queue before destroying the profiler.
            Collect();
            ReleaseLog(csv_);
        }

        void ToggleOverlay() override {
            if (!overlay_) {
                auto overlay = std::make_unique<Overlay>();
                if (!overlay->Initialize(device_.Get(), queue_.Get(), static_cast<unsigned>(slots_.size()), format_)) {
                    OutputDebugStringA("[Profiler] Failed to create the HUD.\n");
                    return;
                }
                overlay_ = std::move(overlay);
            }
            show_ = !show_;
            ResetClock();
        }

        void ToggleRecording() override {
            if (csv_) {
                ReleaseLog(csv_);
                Collect();
                return;
            }
            if (!show_) ToggleOverlay();
            SYSTEMTIME t;
            GetLocalTime(&t);
            char path[128];
            std::snprintf(path, sizeof(path), "voxel-profile-%04u%02u%02u-%02u%02u%02u-%03u-%lu-%u.csv",
                          t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
                          GetCurrentProcessId(), ++session_);
            const auto destination = ProfileLog::Directory() / path;
            auto file = std::make_shared<ProfileLog>(destination);
            if (!file->Ready()) {
                FileError();
                return;
            }
            csv_ = std::move(file);
            csvFailed_ = false;
            OutputDebugStringW((L"[Profiler] " + destination.wstring() + L"\n").c_str());
            ResetClock();
        }

        void ResetClock() override { previous_ = {}; }

        FrameMetrics* BeginFrame() override {
            active_ = show_ || csv_;
            if (!active_) {
                if (pending_) Collect();
                ResetClock();
                return nullptr;
            }
            if (!initialized_) {
                initialized_ = true;
                if (!CreateQueries()) {
                    heap_.Reset();
                    OutputDebugStringA("[Profiler] GPU timestamps unavailable. CPU metrics remain active.\n");
                }
            }
            current_ = {};
            current_.id = ++id_;
            current_.overlay = show_;
            stage_ = Clock::now();
            return &current_.metrics;
        }

        void BeforeAcquire() override {
            if (active_) current_.updateMs = Lap();
        }

        void AfterAcquire() override {
            if (!active_) return;
            current_.acquireMs = Lap();
            Collect();
            stage_ = Clock::now();
        }

        RenderProbe* BeginCommands(ID3D12GraphicsCommandList* list, int width, int height) override {
            if (!active_) return nullptr;
            current_.prepareMs = Lap();
            current_.width = width;
            current_.height = height;
            list_ = list;
            nextPass_ = 0;
            timed_ = heap_ && pending_ < slots_.size();
            Start(Pass::Uploads);
            return this;
        }

        void BeforePresent() override {
            if (active_) current_.recordSubmitMs = Lap();
        }

        void EndFrame(std::uint64_t fenceValue, Workload workload) override {
            if (!active_) return;
            current_.presentMs = Lap();
            if (previous_ != Clock::time_point{}) current_.frameMs = Ms(stage_ - previous_).count();
            previous_ = stage_;
            current_.work = workload;
            current_.firstDraw = current_.metrics.firstDraws.AtPresent(stage_);
            current_.memory = memory_.Read(device_.Get(), stage_);
            // The frame ring normally guarantees a free slot after Acquire. Never stall for profiling.
            if (pending_ == slots_.size()) {
                Publish(current_, csv_);
                return;
            }
            slots_[write_] = {current_, fenceValue, csv_, timed_};
            write_ = (write_ + 1) % slots_.size();
            ++pending_;
        }

    private:
        double Lap() {
            const auto now = Clock::now();
            const auto elapsed = Ms(now - stage_).count();
            stage_ = now;
            return elapsed;
        }

        bool CreateQueries() {
            if (FAILED(queue_->GetTimestampFrequency(&frequency_)) || !frequency_) return false;
            D3D12_QUERY_HEAP_DESC desc{};
            desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            desc.Count = static_cast<UINT>(slots_.size()) * (PassCount + 1);
            if (FAILED(device_->CreateQueryHeap(&desc, IID_PPV_ARGS(&heap_)))) return false;
            D3D12_HEAP_PROPERTIES props{};
            props.Type = D3D12_HEAP_TYPE_READBACK;
            props.CreationNodeMask = props.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC buffer{};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = slots_.size() * sizeof(Timestamps);
            buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = buffer.SampleDesc.Count = 1;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            return SUCCEEDED(device_->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &buffer,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback_)));
        }

        UINT Base() const { return static_cast<UINT>(write_) * (PassCount + 1); }

        void Start(Pass pass) override {
            static constexpr const char* names[]{"Uploads", "Shadows", "Normals", "SSAO + Blur", "Main", "Output"};
            static_assert(std::size(names) == PassCount);
            if (nextPass_) PIXEndEvent(list_);
            // Do not resolve unwritten queries if the renderer changes its pass order.
            timed_ = timed_ && nextPass_ == static_cast<unsigned>(pass);
            if (timed_) list_->EndQuery(heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, Base() + nextPass_);
            ++nextPass_;
            PIXBeginEvent(list_, PIX_COLOR(64, 183, 171), "%s", names[static_cast<unsigned>(pass)]);
        }

        void Finish() override {
            PIXEndEvent(list_);
            timed_ = timed_ && nextPass_ == PassCount;
            if (timed_) {
                list_->EndQuery(heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, Base() + PassCount);
                list_->ResolveQueryData(heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, Base(), PassCount + 1,
                                        readback_.Get(), write_ * sizeof(Timestamps));
            }
            // ImGui replaces graphics bindings, so draw it last, outside the measured GPU passes.
            if (show_) overlay_->Draw(list_, current_, history_, csv_ != nullptr, csvFailed_);
            list_ = nullptr;
        }

        void Collect() {
            if (!pending_) return;
            const auto completed = fence_->GetCompletedValue();
            while (pending_) {
                auto& slot = slots_[read_];
                if (completed < slot.fence) break;
                if (slot.resolved && completed != UINT64_MAX) {
                    const D3D12_RANGE range{read_ * sizeof(Timestamps), (read_ + 1) * sizeof(Timestamps)};
                    void* mapped = nullptr;
                    if (SUCCEEDED(readback_->Map(0, &range, &mapped))) {
                        Timestamps ticks;
                        std::memcpy(&ticks, static_cast<const std::byte*>(mapped) + range.Begin, sizeof(ticks));
                        const D3D12_RANGE noWrites{};
                        readback_->Unmap(0, &noWrites);
                        slot.sample.gpu = Decode(ticks, frequency_);
                    }
                }
                Publish(slot.sample, slot.csv);
                ReleaseLog(slot.csv);
                read_ = (read_ + 1) % slots_.size();
                --pending_;
            }
        }

        void FileError() {
            csvFailed_ = true;
            OutputDebugStringA("[Profiler] CSV write failed.\n");
            csv_.reset();
        }

        void ReleaseLog(std::shared_ptr<ProfileLog>& file) {
            // End the file after the last in-flight frame, even if another recording has started.
            if (file && file.use_count() == 1 && !file->Finish()) {
                csvFailed_ = true;
                OutputDebugStringA("[Profiler] Cannot finalize CSV. Check the .part file.\n");
            }
            file.reset();
        }

        void Publish(const Sample& sample, const std::shared_ptr<ProfileLog>& file) {
            history_.Push(sample);
            if (file && !file->Append(sample) && (!csv_ || file == csv_)) FileError();
        }

        ComPtr<ID3D12Device> device_;
        ComPtr<ID3D12CommandQueue> queue_;
        ComPtr<ID3D12Fence> fence_;
        ComPtr<ID3D12QueryHeap> heap_;
        ComPtr<ID3D12Resource> readback_;
        ID3D12GraphicsCommandList* list_ = nullptr;
        std::vector<Slot> slots_;
        DXGI_FORMAT format_;
        std::size_t read_ = 0, write_ = 0, pending_ = 0;
        std::uint64_t frequency_ = 0, id_ = 0;
        unsigned nextPass_ = 0, session_ = 0;
        bool show_ = false, active_ = false, initialized_ = false, timed_ = false;
        Clock::time_point previous_{}, stage_{};
        Sample current_;
        MemorySampler memory_;
        History history_;
        std::unique_ptr<Overlay> overlay_;
        std::shared_ptr<ProfileLog> csv_;
        bool csvFailed_ = false;
    };
}

std::unique_ptr<Profiler> CreateProfiler(ID3D12CommandQueue* queue, ID3D12Fence* fence,
                                         unsigned slots, unsigned rtvFormat) {
    return std::make_unique<DxProfiler>(queue, fence, slots, static_cast<DXGI_FORMAT>(rtvFormat));
}
}
