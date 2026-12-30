#pragma once
#include "Enums.h"
#include "Voxels/WorldSettings.h"
#include "Voxels/StreamBudget.h"
#include <optional>
#include <sstream>
#include <stdexcept>

namespace Common {
    struct VoxelOptions {
        int benchmarkRadius = 0;
        bool gpu = false, gpuGeneration = false;
        bool resume = true, overrideWeather = false, disableFalls = false;
        MeshingMode mode = MeshingMode::Greedy;
        Voxels::WorldConfig config;
        Voxels::StreamMemory limits=Voxels::StreamBudget{}.limit;

        static VoxelOptions Parse(const std::string& commandLine) {
            VoxelOptions options;
            options.config.weather.waterfalls = true;
            std::istringstream args(commandLine);
            bool suppliedSeed = false;
            std::optional<bool> gpu;
            for (std::string arg; args >> arg;) {
                if (arg == "--benchmark") options.benchmarkRadius = 1;
                else if (arg == "--benchmark-large") options.benchmarkRadius = 3;
                else if (arg == "--gpu") gpu = true;
                else if (arg == "--cpu") gpu = false;
                else if (arg == "--generator") {
                    std::string backend;
                    if (!(args >> backend) || (backend!="cpu" && backend!="gpu"))
                        throw std::invalid_argument("Expected --generator cpu|gpu.");
                    options.gpuGeneration = backend=="gpu";
                }
                else if (arg == "--culling") options.mode = MeshingMode::Culling;
                else if (arg == "--stage6") options.config.stage6 = true;
                else if (arg=="--ram-mib" || arg=="--vram-mib") {
                    std::string number;
                    const bool ram=arg=="--ram-mib";
                    if (!(args >> number)) throw std::invalid_argument("Expected a memory limit in MiB.");
                    const auto mib=Voxels::ParseSeed(number);
                    if (mib<(ram ? 128u : 64u))
                        throw std::invalid_argument("Minimum terrain budget is 128 MiB RAM and 64 MiB VRAM.");
                    (ram ? options.limits.ram : options.limits.vram)=mib*Voxels::StreamBudget::MiB;
                }
                else if (arg == "--no-waterfalls") {
                    options.disableFalls = true;
                    options.config.weather.waterfalls = false;
                }
                else if (arg == "--slot") {
                    std::string slot;
                    if (!(args >> slot)) throw std::invalid_argument("Expected --slot 1..999999.");
                    options.config.slot = Voxels::ParseSeed(slot);
                    options.resume = false;
                }
                else if (arg == "--weather") {
                    options.overrideWeather = true;
                    std::string mode;
                    args >> mode;
                    using Sky = Voxels::Precipitation;
                    auto& sky = options.config.weather.mode;
                    if (mode == "clear") sky = Sky::Clear;
                    else if (mode == "rain") sky = Sky::Rain;
                    else if (mode == "snow") sky = Sky::Snow;
                    else if (mode == "auto") sky = Sky::Auto;
                    else throw std::invalid_argument("Expected --weather clear|rain|snow|auto.");
                }
                else if (arg == "--seed") {
                    std::string value;
                    if (suppliedSeed || !(args >> value))
                        throw std::invalid_argument("Expected one --seed <0..4294967295 | random>.");
                    options.config.world.seed = value == "random" ? Voxels::RandomSeed() : Voxels::ParseSeed(value);
                    suppliedSeed = true;
                    options.resume = false;
                }
            }
            if (options.benchmarkRadius) options.config.stage6 = true;
            // The interactive world streams many short-lived chunk meshes.
            // Keep the historical CPU baseline for Stage 6 and benchmarks.
            options.gpu = gpu.value_or(!options.config.stage6);
            if (options.config.stage6) options.config.weather = {};
            if (options.config.stage6 && !options.resume)
                throw std::invalid_argument("Stage 6 and benchmarks use seed 17 without saves. Remove --seed and --slot.");
            if (!options.config.stage6) {
                options.config.world.generatorVersion = Voxels::WorldSettings::WaterVersion;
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
