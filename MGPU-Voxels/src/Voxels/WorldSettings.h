#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <tuple>
#include <utility>

namespace Voxels {
    enum class NoiseDomain : std::uint32_t {
        Terrain = 0, Climate = 0xaa127bd3u, Caves = 0xf32e36adu, Plants = 0x7d2c68b9u,
        Ridge = 0x51b0219fu, Detail = 0xd58947b1u, Moisture = 0x25a3c6bdu,
        Cliffs = 0x83274e91u, TunnelA = 0xb61af52du, TunnelB = 0x39e705c3u, Entrances = 0x2a6d9f71u,
        Veins = 0x692ce5b7u, Springs = 0x79a64d51u
    };

    // The complete identity of a generated world. Y bounds are inclusive.
    struct WorldSettings {
        static constexpr unsigned BiomeVersion = 2;
        static constexpr unsigned CaveVersion = 3;
        static constexpr unsigned FeatureVersion = 4;
        static constexpr unsigned WaterVersion = 5;
        std::uint32_t seed = 17;
        unsigned generatorVersion = 1;
        int minY = 0;
        int maxY = 15;
        int seaLevel = 7;
        int noiseStep = 10;
        int amplitude = 5;
        int caveDepth = 7;       // Cover in blocks outside entrance regions.
        int tunnelWidth = 4;     // Nominal width, local gradient varies.
        int entrancePercent = 20;

        bool HasCaves() const { return generatorVersion >= CaveVersion; }
        bool HasWater() const { return generatorVersion >= WaterVersion; }
        bool HasFeatures() const { return generatorVersion >= FeatureVersion; }

        auto Key() const {
            const bool caves = HasCaves();
            return std::make_tuple(seed, generatorVersion, minY, maxY, seaLevel, noiseStep, amplitude,
                                   caves ? caveDepth : 0, caves ? tunnelWidth : 0, caves ? entrancePercent : 0);
        }
        bool operator<(const WorldSettings& other) const { return Key() < other.Key(); }
        bool operator==(const WorldSettings& other) const { return Key() == other.Key(); }
        void Validate() const;
        [[nodiscard]] std::uint32_t Sample(NoiseDomain domain, int x, int y, int z) const;
    };

    struct ViewSettings {
        static constexpr int MaxRadiusXZ = 128;
        static constexpr int MaxRadiusY = 4;
        int radiusXZ = 3;
        int radiusY = 0;
        // Saved maximum step. Zero was reserved by older saves and selects automatic 1/2/4.
        int MaxLod() const { return lod==0 ? 2 : lod-1; }
        int lod = 0;
        int fpsLimit = 0;
        std::optional<int> gpuTargetPercent;
        static constexpr int WindowSize(int xz, int y) {
            return (2*xz+1) * (2*xz+1) * (2*y+1);
        }
        bool SameRadii(const ViewSettings& other) const {
            return radiusXZ == other.radiusXZ && radiusY == other.radiusY;
        }
        void Validate() const;
    };

    enum class Precipitation { Clear, Rain, Snow, Auto };

    // View effects never participate in WorldSettings::Key or saved block edits.
    struct WeatherSettings {
        Precipitation mode = Precipitation::Clear;
        int intensity = 70, windAngle = 25, windSpeed = 2;
        bool waterfalls = false;
        bool Enabled() const { return waterfalls || (intensity && mode != Precipitation::Clear); }
    };

    struct WorldConfig {
        WorldSettings world;
        ViewSettings view;
        bool stage6 = false;
        WeatherSettings weather;
        // Independent copies of the same generated terrain share the seed.
        unsigned slot = 1;
        auto SaveKey() const { return std::make_pair(slot,world); }
        void Validate() const;
    };

    [[nodiscard]] std::uint32_t RandomSeed();
    [[nodiscard]] std::uint32_t ParseSeed(std::string_view text);
}
