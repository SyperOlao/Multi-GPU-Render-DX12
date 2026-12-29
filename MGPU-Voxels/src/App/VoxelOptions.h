#pragma once
#include "Enums.h"
#include "Voxels/WorldSettings.h"
#include <sstream>
#include <stdexcept>

namespace Common {
    struct VoxelOptions {
        int benchmarkRadius = 0;
        bool gpu = false;
        MeshingMode mode = MeshingMode::Greedy;
        Voxels::WorldConfig config;

        static VoxelOptions Parse(const std::string& commandLine) {
            VoxelOptions options;
            std::istringstream args(commandLine);
            bool suppliedSeed = false;
            for (std::string arg; args >> arg;) {
                if (arg == "--benchmark") options.benchmarkRadius = 1;
                else if (arg == "--benchmark-large") options.benchmarkRadius = 3;
                else if (arg == "--gpu") options.gpu = true;
                else if (arg == "--culling") options.mode = MeshingMode::Culling;
                else if (arg == "--stage6") options.config.stage6 = true;
                else if (arg == "--seed") {
                    std::string value;
                    if (suppliedSeed || !(args >> value))
                        throw std::invalid_argument("Expected one --seed <0..4294967295 | random>.");
                    options.config.world.seed = value == "random" ? Voxels::RandomSeed() : Voxels::ParseSeed(value);
                    suppliedSeed = true;
                }
            }
            if (options.benchmarkRadius) options.config.stage6 = true;
            if (options.config.stage6 && suppliedSeed)
                throw std::invalid_argument("Stage 6 and benchmarks use seed 17. Remove --seed.");
            if (!options.config.stage6) {
                options.config.world.generatorVersion = Voxels::WorldSettings::BiomeVersion;
                options.config.world.amplitude = 28;
                options.config.world.minY = -64;
                options.config.world.maxY = 79;
                options.config.view.radiusY = 2;
            }
            options.config.Validate();
            return options;
        }
    };
}
