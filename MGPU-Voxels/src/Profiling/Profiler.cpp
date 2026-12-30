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
        bool generated = false;
    };

    class DxProfiler final : public Profiler, private RenderProbe {
    public:
        DxProfiler(ID3D12CommandQueue* queue, ID3D12Fence* fence, unsigned slots, DXGI_FORMAT format)
            // Generation starts before Acquire retires the oldest frame.
            : queue_(queue), fence_(fence), slots_(slots + 1), format_(format) {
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
            // F11 only changes visibility while a capture is running.
            if (!csv_) ResetClock();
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
            previous_ = {}; // The first CSV row has no preceding row in this file.
        }

        void ResetClock() override {
            previous_ = {};
            // Pending frames still belong to their CSV, but pre-pause samples
            // must not repopulate the new graph or its last-event labels.
            ignoreThrough_ = id_;
            if (!history_.Frames().empty()) history_ = {};
        }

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
            current_.metrics.restartWorkers = previous_ == TimePoint{};
            timed_ = heap_ && pending_ < slots_.size();
            generating_ = generated_ = false;
            nextTick_ = GraphicsBegin;
            stage_ = Clock::now();
            return &current_.metrics;
        }

        bool TimingGpu() const override { return active_ && timed_; }

        void BeginGeneration(ID3D12GraphicsCommandList* list) override {
            // Pump submits at most one batch per frame, even for many chunks.
            timed_ = timed_ && !generating_ && !generated_;
            generating_ = true;
            if (timed_) Stamp(list, 0);
            PIXBeginEvent(list, PIX_COLOR(64, 183, 171), "Block generation");
        }

        void EndGeneration(ID3D12GraphicsCommandList* list) override {
            PIXEndEvent(list);
            timed_ = timed_ && generating_;
            if (timed_) Stamp(list, 1);
            generating_ = false;
            generated_ = true;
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

        RenderProbe* BeginCommands(ID3D12GraphicsCommandList* list, ID3D12GraphicsCommandList* prologue,
                                   int width, int height) override {
            if (!active_) return nullptr;
            current_.prepareMs = Lap();
            current_.width = width;
            current_.height = height;
            list_ = list;
            nextPass_ = 0;
            timed_ = timed_ && prologue && !generating_;
            if (timed_) Stamp(prologue, nextTick_++);
            Start(Pass::Uploads);
            return this;
        }

        void BeforePresent() override {
            if (active_) current_.recordSubmitMs = Lap();
        }

        void EndFrame(std::uint64_t fenceValue, TimePoint presented, Workload workload) override {
            if (!active_) return;
            current_.presentMs = ElapsedMs(stage_, presented);
            if (previous_ != Clock::time_point{}) current_.frameMs = ElapsedMs(previous_, presented);
            previous_ = presented;
            current_.work = workload;
            current_.firstDraw = current_.metrics.firstDraws.AtPresent(presented);
            current_.memory = memory_.Read(device_.Get(), presented);
            // Acquire normally frees a slot. If the rings diverge, preserve CSV
            // order by retiring the oldest CPU sample without reading busy GPU data.
            // BeginCommands skipped queries for this frame, so its slot is safe.
            if (pending_ == slots_.size()) {
                auto& oldest = slots_[read_];
                Publish(oldest.sample, oldest.csv);
                ReleaseLog(oldest.csv);
                read_ = (read_ + 1) % slots_.size();
                --pending_;
            }
            slots_[write_] = {current_, fenceValue, csv_, timed_ && !list_, generated_};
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
            desc.Count = static_cast<UINT>(slots_.size()) * TimestampCount;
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

        UINT Base() const { return static_cast<UINT>(write_) * TimestampCount; }

        void Stamp(ID3D12GraphicsCommandList* list, UINT offset) {
            list->EndQuery(heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, Base() + offset);
        }

        void Resolve(UINT first, UINT count) {
            list_->ResolveQueryData(heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, Base() + first, count,
                                    readback_.Get(), (Base() + first) * sizeof(std::uint64_t));
        }

        void Start(Pass pass) override {
            static constexpr const char* names[]{"Uploads", "Shadows", "Normals", "SSAO + Blur", "Main", "Output"};
            static_assert(std::size(names) == ScenePassCount);
            if (nextPass_) PIXEndEvent(list_);
            // Do not resolve unwritten queries if the renderer changes its pass order.
            timed_ = timed_ && nextPass_ == static_cast<unsigned>(pass);
            if (timed_ && pass != Pass::Uploads) Stamp(list_, nextTick_++);
            ++nextPass_;
            PIXBeginEvent(list_, PIX_COLOR(64, 183, 171), "%s", names[static_cast<unsigned>(pass)]);
        }

        void Finish() override {
            PIXEndEvent(list_);
            timed_ = timed_ && nextPass_ == ScenePassCount;
            if (timed_) Stamp(list_, nextTick_++); // Output ends here.
            if (show_) {
                PIXBeginEvent(list_, PIX_COLOR(64, 183, 171), "Profiler HUD");
                overlay_->Draw(list_, current_, history_, csv_ != nullptr, csvFailed_);
                PIXEndEvent(list_);
                if (timed_) Stamp(list_, nextTick_++);
            }
        }

        void AfterPresentBarrier() override {
            timed_ = timed_ && nextTick_ + 2 == TimestampCount - (show_ ? 0u : 1u);
            if (timed_) {
                Stamp(list_, nextTick_++); // The back buffer is in PRESENT.
                // Generation has already run on this queue. Never resolve a
                // missing batch or include idle time between submissions.
                const UINT first = generated_ ? 0 : GraphicsBegin;
                Resolve(first, nextTick_ - first);
                Stamp(list_, nextTick_);
                Resolve(nextTick_, 1); // Only this final timestamp copy lies outside the interval.
            }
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
                        slot.sample.gpu = Decode(ticks, frequency_, slot.generated, slot.sample.overlay);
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
            if (sample.id > ignoreThrough_) history_.Push(sample);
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
        std::uint64_t frequency_ = 0, id_ = 0, ignoreThrough_ = 0;
        unsigned nextPass_ = 0, nextTick_ = 0, session_ = 0;
        bool generating_ = false, generated_ = false;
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
