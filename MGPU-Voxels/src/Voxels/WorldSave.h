#pragma once
#include "Weather.h"
#include <SimpleMath.h>
#include <filesystem>
#include <future>
#include <string>

namespace Voxels {
    // Keep the floating origin separate. Adding it to a float loses block
    // fractions at great distances from the starting point.
    struct SavedCamera {
        Cell origin{};
        DirectX::SimpleMath::Vector3 position{}, angles{};
        bool streaming = false;
        bool operator==(const SavedCamera& b) const {
            return origin.x==b.origin.x && origin.y==b.origin.y && origin.z==b.origin.z &&
                   position==b.position && angles==b.angles && streaming==b.streaming;
        }
    };

    class WorldSave {
    public:
        using Clock = std::chrono::steady_clock;
        static constexpr auto Interval = std::chrono::seconds(10);
        static std::string Id(const WorldConfig& config);
        static std::filesystem::path DefaultRoot();

        // Loading is transactional. The caller installs edits only after
        // validation, before terrain requests are submitted.
        WorldSave(std::filesystem::path root, WorldConfig requested, bool resume);
        const WorldConfig& Config() const { return initial_; }
        const std::optional<SavedCamera>& Camera() const { return camera_; }
        TerrainStream::Changes TakeEdits() { return std::move(loaded_); }
        SnowState TakeSnow() { return std::move(snow_); }

        // All owner calls run on the game thread. The writer owns a snapshot.
        void Update(const TerrainStream& terrain, const SavedCamera& camera, const SnowState& snow,
                    bool force = false, Clock::time_point now = Clock::now());
        bool Flush(const TerrainStream& terrain, const SavedCamera& camera, const SnowState& snow);
        bool Busy() const { return writer_.valid(); }
        bool Dirty() const { return saved_!=revision_; }
        const std::string& Error() const { return error_; }

    private:
        struct Result {
            std::optional<std::uint32_t> token;
            std::string error;
        };
        void Finish();
        std::filesystem::path root_;
        std::string id_;
        WorldConfig initial_;
        std::optional<SavedCamera> camera_;
        TerrainStream::Changes loaded_;
        SnowState snow_;
        std::optional<std::uint32_t> token_;
        std::uint64_t revision_=1, saved_=0, submitted_=0;
        std::uint64_t observedSnow_=0;
        std::uint64_t observed_=0, evictions_=0, submittedTerrain_=0, savedTerrain_=0;
        Clock::time_point next_ = Clock::now()+Interval;
        bool requested_=false;
        std::string error_;
        std::future<Result> writer_;
    };
}
