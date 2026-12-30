#include "WorldSettings.h"
#include <charconv>
#include <random>
#include <stdexcept>
#include <string>

namespace Voxels {
    void WorldSettings::Validate() const {
        if (generatorVersion < 1 || generatorVersion > WaterVersion)
            throw std::invalid_argument("Unsupported generator version.");
        if (minY < -2048 || maxY > 2047 || minY > maxY)
            throw std::invalid_argument("Expected -2048 <= min Y <= max Y <= 2047.");
        if (seaLevel < minY || seaLevel > maxY)
            throw std::invalid_argument("Sea level must be within the Y bounds.");
        if (noiseStep < 2 || noiseStep > 256)
            throw std::invalid_argument("Noise step must be between 2 and 256 blocks.");
        if (amplitude < 0 || amplitude > seaLevel - minY || amplitude > maxY - seaLevel)
            throw std::invalid_argument("Sea level +/- amplitude must fit the Y bounds.");
        if (HasCaves() &&
            (caveDepth < 1 || caveDepth > 64 || tunnelWidth < 1 || tunnelWidth > 8 ||
             entrancePercent < 0 || entrancePercent > 100))
            throw std::invalid_argument("Expected depth 1..64, width 1..8 and entrance chance 0..100%.");
    }

    std::uint32_t WorldSettings::Sample(NoiseDomain domain, int x, int y, int z) const {
        // Domain zero at Y=0 keeps the original stage 6 height field bit-for-bit.
        std::uint32_t h = seed ^ static_cast<std::uint32_t>(domain);
        h ^= static_cast<std::uint32_t>(x) * 0x9e3779b9u;
        h ^= static_cast<std::uint32_t>(y) * 0xc2b2ae35u;
        h ^= static_cast<std::uint32_t>(z) * 0x85ebca6bu;
        h ^= h >> 16;
        h *= 0x7feb352du;
        h ^= h >> 15;
        h *= 0x846ca68bu;
        return h ^ (h >> 16);
    }

    void ViewSettings::Validate() const {
        if (radiusXZ < 0 || radiusXZ > MaxRadiusXZ || radiusY < 0 || radiusY > MaxRadiusY)
            throw std::invalid_argument("Chunk radius XZ must be 0.." + std::to_string(MaxRadiusXZ) +
                                        " and Y must be 0.." + std::to_string(MaxRadiusY) + ".");
        if (lod < 0 || lod > 2 || fpsLimit < 0 ||
            (gpuTargetPercent && (*gpuTargetPercent < 0 || *gpuTargetPercent > 100)))
            throw std::invalid_argument("Invalid LOD, FPS limit or GPU target.");
    }

    void WorldConfig::Validate() const {
        world.Validate();
        view.Validate();
        if (!slot || slot>999999)
            throw std::invalid_argument("World slot must be 1..999999.");
        if (weather.mode < Precipitation::Clear || weather.mode > Precipitation::Auto ||
            weather.intensity < 0 || weather.intensity > 100 || weather.windSpeed < 0 ||
            weather.windSpeed > 12 || weather.windAngle < 0 || weather.windAngle > 359)
            throw std::invalid_argument("Weather: intensity 0..100, wind speed 0..12, angle 0..359.");
        if (stage6 && (!(world == WorldSettings{}) || view.radiusXZ != 3 || view.radiusY != 0))
            throw std::invalid_argument("The stage 6 profile has fixed world and streaming settings.");
    }

    std::uint32_t RandomSeed() {
        return std::random_device{}();
    }

    std::uint32_t ParseSeed(std::string_view text) {
        if (text.empty()) throw std::invalid_argument("Enter a seed.");
        std::uint32_t seed;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), seed);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
            throw std::invalid_argument("Enter a decimal seed between 0 and 4294967295.");
        return seed;
    }
}
