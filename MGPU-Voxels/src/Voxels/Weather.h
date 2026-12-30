#pragma once
#include "TerrainStream.h"
#include <SimpleMath.h>
#include <random>

namespace Voxels {
    enum class EffectKind { Rain, Snow, Spray, Ring, Foam, Stream, Melt };

    // Mirrors EffectData in VoxelWater.hlsl. Streams use half-width and
    // half-length vectors. Droplets use velocity and camera-facing billboards.
    struct EffectData {
        DirectX::SimpleMath::Vector3 across;
        float width;
        DirectX::SimpleMath::Vector3 along;
        float height;
        float kind, alpha, phase, variation;
    };
    static_assert(sizeof(EffectData) == 48);

    struct WeatherSprite {
        DirectX::SimpleMath::Vector3 center;
        EffectData data;
    };

    struct Waterfall {
        Cell source, impact;
        BlockType target;
        int Drop() const { return source.y-impact.y; }
    };

    class Weather {
        using Vec = DirectX::SimpleMath::Vector3;
    public:
        static constexpr unsigned MaxParticles = 6144, MaxFalls = 24, MaxSegments = 48;
        static constexpr double Step = 1.0/60;
        // A window change rebuilds the collision snapshot. Edits update it in place.
        void Publish(const VoxelWorld& world, const TerrainStream& terrain,
                     const std::vector<Cell>& changes = {}, bool streaming = false);
        void Configure(WeatherSettings options);
        void Update(double seconds, Vec eye, Cell renderOrigin);
        void Reset();

        const std::vector<WeatherSprite>& Sprites() const { return sprites_; }
        const std::vector<Waterfall>& Falls() const { return falls_; }
        unsigned ParticleCount() const { return static_cast<unsigned>(particles_.size()); }
        float SnowFraction() const { return snow_; }
        unsigned Ticks() const { return ticks_; }
        std::size_t PoolBytes() const;

    private:
        struct Column {
            int top, ground;
            BlockType material;
            unsigned char temperature, humidity;
            bool known;
        };
        struct Particle {
            Vec p, velocity;
            float age, life, size, phase;
            EffectKind kind;
            bool waterfall;
        };
        Column* At(int x,int z);
        Column* Below(Vec p);
        float Surface(Vec p, const Column& column) const;
        void PublishChanges(const VoxelWorld& world, const TerrainStream& terrain,
                          const std::vector<Cell>& changes);
        void FindFalls();
        void FindFall(int cx, int cz);
        void Tick(Vec eye);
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
        int width_ = 0, depth_ = 0, ceiling_ = 0, floor_ = 0;
        std::vector<Column> columns_;
        std::vector<Particle> particles_, births_;
        std::vector<WeatherSprite> sprites_;
        std::vector<Waterfall> falls_;
        std::mt19937 rng_;
        double elapsed_ = 0;
        unsigned ticks_ = 0;
        float snow_ = 0, emission_ = 0, density_ = 0;
        bool climateReady_ = false;
    };
}
