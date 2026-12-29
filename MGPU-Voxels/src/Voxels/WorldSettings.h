#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <tuple>

namespace Voxels {
    enum class NoiseDomain : std::uint32_t {
        Terrain = 0, Climate = 0xaa127bd3u, Caves = 0xf32e36adu, Plants = 0x7d2c68b9u,
        Ridge = 0x51b0219fu, Detail = 0xd58947b1u, Moisture = 0x25a3c6bdu
    };

    // The complete identity of a generated world. Y bounds are inclusive.
    struct WorldSettings {
        static constexpr unsigned BiomeVersion = 2;
        std::uint32_t seed = 17;
        unsigned generatorVersion = 1;
        int minY = 0;
        int maxY = 15;
        int seaLevel = 7;
        int noiseStep = 10;
        int amplitude = 5;

        auto Key() const {
            return std::tie(seed, generatorVersion, minY, maxY, seaLevel, noiseStep, amplitude);
        }
        bool operator<(const WorldSettings& other) const { return Key() < other.Key(); }
        bool operator==(const WorldSettings& other) const { return Key() == other.Key(); }
        void Validate() const;
        [[nodiscard]] std::uint32_t Sample(NoiseDomain domain, int x, int y, int z) const;
    };

    struct ViewSettings {
        int radiusXZ = 3;
        int radiusY = 0;
        // Reserved for the LOD and load controllers. Never affect generated blocks.
        int lod = 0;
        int fpsLimit = 0;
        std::optional<int> gpuTargetPercent;
        void Validate() const;
    };

    struct WorldConfig {
        WorldSettings world;
        ViewSettings view;
        bool stage6 = false;
        void Validate() const;
    };

    [[nodiscard]] std::uint32_t RandomSeed();
    [[nodiscard]] std::uint32_t ParseSeed(std::string_view text);
}
