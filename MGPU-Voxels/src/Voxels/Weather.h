#pragma once
#include "TerrainStream.h"
#include <SimpleMath.h>
#include <map>
#include <random>

namespace Voxels {
    enum class EffectKind { Rain, Snow, Spray, Ring, Foam, Melt };

    // Mirrors EffectData in Weather.hlsli.
    struct EffectData {
        float width;
        DirectX::SimpleMath::Vector3 along;
        float height;
        float kind, alpha, phase, variation;
    };
    static_assert(sizeof(EffectData) == 36);

    struct WeatherSprite {
        DirectX::SimpleMath::Vector3 center;
        EffectData data;
    };

    // One instance per exposed top face. The base is relative to the render
    // origin and depth is measured in blocks, independent of the block ID.
    struct SnowCap {
        DirectX::SimpleMath::Vector3 base;
        float depth;
    };
    static_assert(sizeof(SnowCap)==16);

    // World-space X/Z columns only need an entry while they have less
    // snow than the rest of the world (e.g. a newly exposed surface).
    struct SnowState {
        float depth = 0;
        std::map<std::pair<int,int>,float> local;
        std::uint64_t revision = 0; // Change tracking only, never serialized.
    };

    struct Waterfall {
        Cell source, impact;
        BlockType target;
        int Drop() const { return source.y-impact.y; }
    };

    class Weather {
        using Vec = DirectX::SimpleMath::Vector3;
    public:
        static constexpr unsigned MaxParticles = 6144, MaxFalls = 24;
        static constexpr double Step = 1.0/60;
        static constexpr unsigned MaxStepsPerFrame = 2;
        static constexpr float MaxSnowDepth = .25f;
        // A window change rebuilds the collision snapshot. Edits update it in place.
        void Publish(VoxelWorld& world, const TerrainStream& terrain,
                     const std::vector<Cell>& changes = {}, bool streaming = false,
                     std::vector<Cell>* changedWater = nullptr);
        void Configure(WeatherSettings options);
        void Update(double seconds, Vec eye, Cell renderOrigin);
        void Reset();
        void Suspend();
        void RestoreSnow(SnowState state);
        const SnowState& Snow() const { return pack_; }

        const std::vector<WeatherSprite>& Sprites() const { return sprites_; }
        const std::vector<SnowCap>& SnowCover() const { return cover_; }
        const std::vector<Waterfall>& Falls() const { return falls_; }
        unsigned ParticleCount() const { return static_cast<unsigned>(particles_.size()); }
        float SnowFraction() const { return snow_; }
        float Overcast() const {
            return options_.mode==Precipitation::Clear ? 0.f : density_*(options_.intensity*.01f);
        }
        unsigned Ticks() const { return ticks_; }
        std::size_t PoolBytes() const;

    private:
        struct Column {
            int top, ground;
            BlockType material;
            unsigned char temperature, humidity;
            bool known;
            unsigned surfaceVersion = 0;
            std::uint8_t drops[4]{};
            float snowDepth = 0;
            bool CollectsSnow() const {
                return known && material!=BlockType::Air && material!=BlockType::Water;
            }
        };
        struct Particle {
            Vec p, velocity;
            float age, life, size, phase;
            EffectKind kind;
            bool waterfall;
        };
        Column* At(int x,int z);
        Column* Below(Vec p);
        float Surface(Vec p, Column& column) const;
        bool PublishTerrain(const VoxelWorld& world,const TerrainStream& terrain,
                            const std::vector<Cell>& changes,bool streaming);
        struct FallRoute {
            Cell impact{};
            // Includes blocked outlets and probes just outside the active window.
            std::vector<ChunkCoord> sampled;
            using Entry=std::pair<std::uint16_t,std::uint8_t>;
            std::map<ChunkCoord,std::vector<Entry>> water;
            std::vector<Waterfall> impacts;
            bool dirty=true, active=false;
        };
        void TraceFall(const Waterfall& fall,FallRoute& route) const;
        void UpdateWaterfalls(VoxelWorld& world,std::vector<Cell>* changed);
        bool PublishChanges(const VoxelWorld& world, const TerrainStream& terrain,
                            const std::vector<Cell>& changes);
        void FindFalls();
        void FindFall(int cx, int cz);
        void Tick(Vec eye);
        void ClearSurface(int x,int z,Column& col);
        void ApplySnow();
        void SettleSnow();
        void BuildCover(Vec eye,Vec translation);
        void Precipitate(Vec eye, Vec wind, bool start);
        void Emit(Particle particle);
        void Splash(Vec contact, bool water, int drop);
        void BuildSprites(Vec eye,Vec translation);
        float Random() { return static_cast<float>(rng_() >> 8) * (1.f/16777216.f); }
        WeatherSettings options_;
        WorldSettings world_;
        std::optional<VoxelWorld> snapshot_;
        // Integer translation + small local floats preserve world positions
        // through a camera rebase. Y stays in absolute block coordinates.
        Cell origin_{};
        Vec previousEye_{};
        int width_ = 0, depth_ = 0, ceiling_ = 0, floor_ = 0;
        std::vector<Column> columns_;
        std::vector<Particle> particles_, births_;
        std::vector<WeatherSprite> sprites_;
        std::vector<SnowCap> cover_;
        SnowState pack_;
        std::vector<Waterfall> falls_, impacts_;
        std::map<Cell,FallRoute> routes_;
        std::size_t routeBytes_=0;
        std::mt19937 rng_;
        double elapsed_ = 0;
        unsigned ticks_ = 0, surfaceVersion_ = 0;
        float snow_ = 0, emission_ = 0, density_ = 0;
        bool climateReady_ = false;
    };
}
