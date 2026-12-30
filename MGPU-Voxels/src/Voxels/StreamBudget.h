#pragma once
#include "GenerationQueue.h"
#include <algorithm>
#include <cstdint>

namespace Voxels {
    struct StreamMemory {
        std::uint64_t ram=0, vram=0;
        StreamMemory operator+(StreamMemory b) const { return {ram+b.ram,vram+b.vram}; }
        bool Fits(StreamMemory limit) const { return ram<=limit.ram && vram<=limit.vram; }
    };

    // Budget for the chunk pipeline, independent of fixed render targets and game assets.
    struct StreamBudget {
        static constexpr std::uint64_t KiB=1024, MiB=1024*KiB;
        static constexpr std::uint64_t Page=64*KiB;
        static constexpr std::uint64_t Aligned(std::uint64_t bytes) { return (bytes+Page-1)/Page*Page; }
        StreamMemory limit{512*MiB,512*MiB};
        bool gpu=true;
        bool prefetch=true;
        int radiusCap=ViewSettings::MaxRadiusXZ;
        bool gpuGeneration=false;

        struct Plan {
            int radius;
            bool prefetch;
            StreamMemory reserve;
        };

        // Include the worst-case worker queue, upload/readback staging, mesh
        // scratch, and a complete batch of retiring GPU versions. CPU models
        // are charged separately until their last frame releases them.
        static constexpr StreamMemory Fixed{GenerationQueue::MaxBytes+80*MiB, 2*MiB};

        static StreamMemory Reserve(int radius,int layers,int outerLayers,bool ring) {
            const std::uint64_t side=2*radius+1, outer=side+(ring ? 2 : 0);
            const auto entries=outer*outer*(ring ? outerLayers : layers);
            // 4 KiB covers a packed palette, request, sort keys and map nodes.
            // Per active slot allow for scene data, three frames of constants
            // and water ranges, plus one strip of fading objects and occluders.
            const auto columns=outer*outer*(sizeof(SurfaceTile)+128);
            const auto overlap=(side+2)*(side+2)*(layers+2);
            return Fixed + StreamMemory{columns+entries*4*KiB+overlap*16*KiB,0};
        }

        Plan Fit(const ViewSettings& view,int layers,int outerLayers,StreamMemory protectedData,
                 StreamMemory live={}) const {
            int radius=std::min(view.radiusXZ,radiusCap);
            bool ring=prefetch;
            for (;;) {
                auto reserve=Reserve(radius,layers,outerLayers,ring)+protectedData;
                if (gpuGeneration) {
                    // A slice takes 4 KiB, but even a single surviving slice
                    // pins its whole page after arbitrary edits and evictions.
                    const std::uint64_t side=2*radius+1+(ring ? 2 : 0);
                    reserve.vram+=side*side*(ring ? outerLayers : layers)*Page;
                }
                const std::uint64_t count=(2*radius+1)*(2*radius+1)*layers;
                // Reserve one output per coordinate up front. Exact CPU buffer
                // sizes and simultaneous old/new versions are checked at upload.
                const StreamMemory outputs{std::max(live.ram,gpu ? 0 : count*64*KiB),
                                           std::max(live.vram,count*(gpu ? Page : 2*Page))};
                if ((reserve+outputs).Fits(limit) || (!radius && !ring)) return {radius,ring,reserve};
                if (ring) ring=false;
                else --radius;
            }
        }
    };
}
