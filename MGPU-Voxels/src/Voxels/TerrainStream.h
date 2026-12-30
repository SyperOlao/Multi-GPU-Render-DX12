#pragma once
#include "StreamBudget.h"
#include <chrono>
#include <deque>
#include <map>
#include <set>
#include <unordered_set>
#include <vector>

namespace Profiling { struct GenerationProbe; }

namespace Voxels {
    class GpuGenerator;
    enum class CellStatus { Ready, Pending, Unloaded, OutsideWorld };
    struct CellSample {
        CellStatus status;
        std::optional<BlockType> block;
    };

    class TerrainStream {
    public:
        struct Change {
            BlockType type;
            std::optional<BlockType> original;
            // A decoded delta has already been checked before publication.
            // Only a new edit to a loading chunk needs a fallback generation.
            bool pending = false;
            // Zero encodes a regular block (including full water).
            std::uint8_t waterLevel = 0;
        };
        using Changes = std::map<ChunkCoord, std::map<int, Change>>;
        static constexpr unsigned StartsPerFrame = 12;
        static constexpr unsigned PrefetchPerFrame = 4;
        static constexpr unsigned ResultsPerFrame = 12;
        static constexpr auto ApplyBudget = std::chrono::microseconds(1000);
        struct Stats {
            unsigned started = 0, prefetched = 0, applied = 0, stale = 0;
            bool paused = false;
            double prepareMs = 0, generateMs = 0, editMs = 0, transferMs = 0;
            std::uint64_t readbackBytes = 0;
        };

        explicit TerrainStream(const WorldConfig& config = {},
                               GenerationQueue::Generator generator = VoxelTerrain::GenerateChunk,
                               unsigned workers = GenerationQueue::MaxWorkers)
            : config_(config), queue_(std::move(generator), workers) { config_.Validate(); }

        const WorldConfig& Config() const { return config_; }
        void SetBudget(StreamBudget budget) { budget_=budget; previous_.reset(); }
        const StreamBudget& Budget() const { return budget_; }
        const StreamBudget::Plan& Plan() const { return plan_; }
        StreamMemory ProtectedMemory() const;
        bool Following(ChunkCoord camera) const {
            return previous_ && *previous_==camera &&
                   StreamBudget::Aligned(ProtectedMemory().ram)==plannedEdits_;
        }
        ChunkWindow Window(ChunkCoord camera, int padding = 0) const;
        CellSample Sample(const VoxelWorld& world, Cell p) const;
        void Open(VoxelWorld& world, const WorldConfig& config);
        bool Edit(VoxelWorld& world, Cell p, BlockType type);
        static constexpr double WaterStep = 1.0/20;
        bool UpdateWater(VoxelWorld& world, double seconds, bool paused = false,
                         std::vector<Cell>* changedCells = nullptr);
        void ClearEdits() {
            ResetWater();
            if (edits_.erase(config_.SaveKey())) {
                CountEdits();
                ++revision_;
            }
        }
        const Changes& Edits() const;
        void RestoreEdits(const WorldConfig& config, Changes edits);
        void UpdateView(const WorldConfig& config);
        std::uint64_t Revision() const { return revision_; }
        std::uint64_t Evictions() const { return evictions_; }
        void Cancel(VoxelWorld& world);
        void Reload(VoxelWorld& world);
        void SetGenerator(std::shared_ptr<GpuGenerator> gpu) { gpu_ = std::move(gpu); }
        bool GpuGeneration() const { return useGpu_; }
        bool SetGpuGeneration(VoxelWorld& world, bool enabled, bool refresh);

        // These calls only plan work and promote cached blocks. Pump never waits for a job.
        void Move(VoxelWorld& world, ChunkCoord first, ChunkCoord last);
        unsigned Follow(VoxelWorld& world, ChunkCoord camera,
                        const std::function<bool(ChunkCoord)>& visible = {}, StreamMemory live = {});
        Stats Pump(VoxelWorld& world, bool uploadsFull = false, bool prefetch = true,
                   Profiling::GenerationProbe* probe = nullptr);
        std::size_t Pending() const { return requests_.size(); }
        unsigned ActivePending() const { return activePending_; }
        unsigned InFlight() const { return queue_.Outstanding()+GpuJobs(); }
        bool Idle() const { return requests_.empty() && !InFlight(); }
        std::size_t Cached() const { return cache_.size(); }
        std::shared_ptr<const SurfaceTile> Columns(ChunkCoord c) const;
        // A roof built above the visible window still shelters the column.
        std::vector<Cell> ObstaclesAbove(ChunkWindow active) const;
        std::size_t SurfaceCount() const { return surfaces_.size(); }

    private:
        struct Request {
            ChunkTicket ticket;
            bool submitted = false;
            std::optional<Cell> edit;
            bool refreshing = false;
        };
        void RequestChunk(const VoxelWorld& world, ChunkCoord c);
        unsigned Resize(VoxelWorld& world, ChunkWindow active, ChunkWindow outer);
        GenerationQueue::Job Snapshot(const Request& request) const;
        bool ApplyEdit(VoxelWorld& world, Cell p, BlockType type, int level, bool manual);
        void RefreshDetail(VoxelWorld& world, ChunkCoord c) const;
        void RestoreWater(VoxelWorld& world, ChunkCoord c);
        void ResetWater();
        void WakeWater(const VoxelWorld& world, Cell p);
        bool TickWater(VoxelWorld& world, std::vector<Cell>* changedCells);

        struct CellHash {
            std::size_t operator()(Cell p) const {
                return std::uint32_t(p.x)*73856093u ^ std::uint32_t(p.y)*19349663u ^ std::uint32_t(p.z)*83492791u;
            }
        };
        std::deque<Cell> activeWater_;
        std::unordered_set<Cell,CellHash> queuedWater_;
        double waterTime_ = 0;
        unsigned waterTick_ = 0;

        void CountEdits();
        StreamBudget budget_;
        StreamBudget::Plan plan_{};
        std::uint64_t editCells_=0, editChunks_=0, plannedEdits_=0;
        WorldConfig config_;
        std::map<std::pair<unsigned,WorldSettings>, Changes> edits_;
        std::uint64_t revision_ = 0, evictions_ = 0;
        std::optional<ChunkCoord> previous_;
        struct CachedChunk {
            VoxelChunk blocks;
            std::shared_ptr<const GpuBlocks> generated;
        };
        std::map<ChunkCoord, CachedChunk> cache_;
        std::map<std::pair<int,int>, std::shared_ptr<const SurfaceTile>> surfaces_;
        std::map<ChunkCoord, Request> requests_;
        std::vector<ChunkCoord> waiting_; // Highest priority at the back.
        std::uint64_t generation_ = 0;
        unsigned activePending_ = 0;
        unsigned GpuJobs() const;
        bool useGpu_ = false;
        std::shared_ptr<GpuGenerator> gpu_;
        GenerationQueue queue_;
    };
}
