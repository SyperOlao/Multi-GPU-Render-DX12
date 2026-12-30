//
// Created by SyperOlao on 17.12.2026.
//

#include "VoxelTerrain.h"
#include "TerrainFeatures.h"

#include <algorithm>
#include <climits>
#include <cstdlib>

namespace {
    using namespace Voxels;
    struct Axis {
        int node;
        int offset;
    };

    Axis SplitAxis(int p, int step) {
        int q = p / step;
        int r = p % step;
        if (r < 0) {
            --q;
            r += step;
        }
        return {q, r};
    }

    int LegacyHeight(int x, int z, const Voxels::WorldSettings& settings) {
        const int step = settings.noiseStep;
        const auto [ix, u] = SplitAxis(x, step);
        const auto [iz, v] = SplitAxis(z, step);
        const auto node = [&](int i, int j) {
            const auto h = settings.Sample(Voxels::NoiseDomain::Terrain, i, 0, j);
            return static_cast<int>(h % (2 * settings.amplitude + 1));
        };
        // Interpolate nonnegative offsets, including when the sea level is below zero.
        const int row0 = node(ix, iz) * (step - u) + node(ix + 1, iz) * u;
        const int row1 = node(ix, iz + 1) * (step - u) + node(ix + 1, iz + 1) * u;
        const int total = row0 * (step - v) + row1 * v;
        const int scale = step * step;
        return settings.seaLevel + 1 - settings.amplitude + (total + scale / 2) / scale;
    }

    // Version 2 uses signed Q12 values throughout. Wavelengths are in noiseStep units.
    constexpr int Unit = 4096;
    struct Spectrum {
        NoiseDomain domain;
        int wavelength, gain, octaves, persistence;
    };
    struct Version2 {
        // Fixed origin places the four transition zones near spawn for the reference seed.
        static constexpr int originX = 144, originZ = -80;
        static constexpr Spectrum land{NoiseDomain::Terrain, 12, 5500, 4, 1950};
        static constexpr Spectrum ridge{NoiseDomain::Ridge, 5, 5500, 3, 1840};
        static constexpr Spectrum detail{NoiseDomain::Detail, 1, 4096, 3, 1850};
        static constexpr Spectrum heat{NoiseDomain::Climate, 10, 5900, 3, 1600};
        static constexpr Spectrum rain{NoiseDomain::Moisture, 8, 6100, 3, 1750};
    };

    int Mul(int a, int b) { return a*b / Unit; }
    int Saturate(int value) { return std::clamp(value,0,Unit); }
    int Smooth(int t) { return Mul(Mul(t,t),3*Unit-2*t); }
    int Ramp(int lo, int hi, int value) { return Smooth(Saturate((value-lo)*Unit/(hi-lo))); }
    int Mix(int a, int b, int t) { return a + Mul(b-a,t); }
    std::uint8_t Byte(int v) { return static_cast<std::uint8_t>((Saturate(v)*255 + Unit/2) / Unit); }

    Axis NoiseAxis(std::int64_t p, int step, int phase) {
        // The extra cell of the slope stencil may lie outside the signed 32-bit world.
        p += std::int64_t(step)*phase/13;
        const int offset = static_cast<int>((p % step + step) % step);
        return {static_cast<int>((p-offset)/step), Smooth(offset*Unit/step)};
    }

    int Noise(std::int64_t x, std::int64_t z, const WorldSettings& w, const Spectrum& field) {
        int step = w.noiseStep*field.wavelength;
        int weight = Unit, total = 0, sum = 0;
        for (int i=0; i<field.octaves; ++i) {
            const auto [ix,u] = NoiseAxis(x+Version2::originX,step,3+i);
            const auto [iz,v] = NoiseAxis(z+Version2::originZ,step,7-i);
            const auto node = [&](int a, int b) {
                return static_cast<int>(w.Sample(field.domain,a,i+1,b) >> 19) - Unit;
            };
            const int a = Mix(node(ix,iz),node(ix+1,iz),u);
            const int b = Mix(node(ix,iz+1),node(ix+1,iz+1),u);
            sum += weight*Mix(a,b,v);
            total += weight;
            weight = Mul(weight,field.persistence);
            step = std::max(2,step/2);
        }
        return std::clamp(Mul(sum/total,field.gain),-Unit,Unit);
    }

    // Sample along a vertical line. Cache the two interpolated XZ planes while
    // traversing a noise cell. No samples depend on neighboring chunk residency.
    struct VerticalField {
        const WorldSettings& world;
        NoiseDomain domain;
        Axis x, z;
        int stepY;
        int layer = INT_MIN, lower = 0, upper = 0;

        VerticalField(const WorldSettings& w, NoiseDomain field, int wx, int wz, int span, int height)
            : world(w), domain(field), x(NoiseAxis(wx,span,3)), z(NoiseAxis(wz,span,7)), stepY(height) {}

        int Plane(int y) const {
            const auto node = [&](int i, int j) {
                return static_cast<int>(world.Sample(domain,x.node+i,y,z.node+j) >> 19) - Unit;
            };
            return Mix(Mix(node(0,0),node(1,0),x.offset),Mix(node(0,1),node(1,1),x.offset),z.offset);
        }

        int At(int y) {
            const auto [iy,v] = NoiseAxis(y,stepY,5);
            if (iy != layer) {
                lower = Plane(iy);
                upper = Plane(iy+1);
                layer = iy;
            }
            return Mix(lower,upper,v);
        }
    };

    int CaveCover(int x, int z, const WorldSettings& w) {
        // Choose whole entrance regions, then soften their borders. A random
        // decision per voxel would turn the roof into a screen of pinholes.
        const auto [ix,u] = NoiseAxis(x,24,3);
        const auto [iz,v] = NoiseAxis(z,24,7);
        const auto node = [&](int i, int j) {
            const auto roll = w.Sample(NoiseDomain::Entrances,ix+i,0,iz+j)%100;
            return roll < static_cast<unsigned>(w.entrancePercent) ? Unit : 0;
        };
        const int opening = Mix(Mix(node(0,0),node(1,0),u),Mix(node(0,1),node(1,1),u),v);
        return Mul(w.caveDepth, Unit-Ramp(1000,2900,opening));
    }

    struct Volume {
        const WorldSettings& world;
        const SurfaceColumn& column;
        VerticalField cliffs, halls, tunnelA, tunnelB;

        Volume(int x, int z, const WorldSettings& w, const SurfaceColumn& c)
            : world(w), column(c), cliffs(w,NoiseDomain::Cliffs,x,z,12,5),
              halls(w,NoiseDomain::Caves,x,z,19,11), tunnelA(w,NoiseDomain::TunnelA,x,z,14,12),
              tunnelB(w,NoiseDomain::TunnelB,x,z,14,12) {}

        // Signed Q12 density. Zero is rock before the cave and support tests.
        bool Rock(int y) {
            // Extend the floor only for the support test. Output is clipped to the world.
            if (y <= world.minY) return true;
            if (y > world.seaLevel+world.amplitude) return false;
            const int depth = column.baseY-y;
            int density = depth*Unit;
            if (column.displacement && std::abs(depth) <= column.displacement)
                density += column.displacement*cliffs.At(y);
            if (density < 0) return false;
            if (density < column.cover*Unit) return true;

            // Chambers occupy the high part of a broad field. Two intersecting
            // zero bands form narrow winding tubes through and between them.
            if (halls.At(y) > 1950) return false;
            const int width = world.tunnelWidth*155;
            return std::abs(tunnelA.At(y)) >= width || std::abs(tunnelB.At(y)) >= width;
        }

        // Discard one- and two-cell flakes left by a cut. A cell survives if
        // it belongs to a vertical run of three. Both halos use global Y.
        template<int Count>
        std::uint32_t Mask(int first) {
            static_assert(Count > 0 && Count+4 <= 32);
            std::uint32_t raw = 0;
            for (int i=0; i<Count+4; ++i)
                if (Rock(first+i-2)) raw |= 1u << i;
            const auto runs = raw & (raw >> 1) & (raw >> 2);
            return (runs | (runs >> 1) | (runs >> 2)) & ((1u << Count)-1);
        }
    };

    // Returns the number of cells available for the surface and its subsoil.
    int ShapeVolume(int x, int z, const WorldSettings& w, SurfaceColumn& column) {
        column.baseY = column.y;
        const auto mountains = static_cast<unsigned>(Biome::SnowyMountains);
        const int rock = Ramp(45,200,std::max(column.slope,column.weights[mountains]));
        column.displacement = static_cast<std::uint8_t>(Mul(std::min(10,w.amplitude),rock));
        column.cover = static_cast<std::uint8_t>(CaveCover(x,z,w));
        Volume volume(x,z,w,column);
        int top = std::min(w.seaLevel+w.amplitude, column.baseY+column.displacement);
        // Search in small bands. The solid world floor terminates the search.
        auto band = volume.Mask<8>(top-7);
        while (!band) {
            top -= 8;
            band = volume.Mask<8>(top-7);
        }
        while (!(band & 0x80u)) {
            --top;
            band <<= 1;
        }
        column.y = static_cast<std::int16_t>(top);

        // Look below the entire soil profile, even across a Y seam. Leave a
        // stone ceiling and never resume a broken soil layer on a cave floor.
        if (top < column.baseY-3) return 0;
        int soil = 0;
        while (soil < 4 && top-soil > w.minY && volume.Rock(top-soil-1)) ++soil;
        return soil;
    }

    struct Relief {
        int land, ridge, detail;
        int Potential() const { return land/2 + ridge/3 + detail/8; }
    };

    Relief SampleRelief(std::int64_t x, std::int64_t z, const WorldSettings& w) {
        const int ridge = Unit - std::abs(Noise(x,z,w,Version2::ridge));
        return {Noise(x,z,w,Version2::land), Mul(ridge,ridge), Noise(x,z,w,Version2::detail)};
    }

    SurfaceColumn Blend(int x, int z, const WorldSettings& w, Relief r, int dx, int dz) {
        // Central differences use the underlying relief, before a biome changes its shape.
        const int slope = Saturate((std::abs(dx)+std::abs(dz))*w.amplitude/8);
        const int heat = Saturate((Unit + Noise(x,z,w,Version2::heat))/2 - r.land/6);
        const int rain = Saturate((Unit + Noise(x,z,w,Version2::rain))/2 - r.land/12);
        const int peaks = Ramp(850,2900,r.land + r.ridge/3 + slope/3 - heat/3);
        const int dry = Mul(Ramp(1920,2960,heat),Unit-Ramp(960,2100,rain));
        const int wet = Mul(Ramp(1800,2750,rain),Unit-slope/2);
        const int desert = Mul(Unit-peaks,dry);
        const int forest = Mul(Unit-peaks-desert,wet);
        const int plains = Unit-peaks-desert-forest;
        const std::array<int,4> weights{plains,forest,desert,peaks};
        const auto best = std::max_element(weights.begin(),weights.end()) - weights.begin();

        // Blend signed heights before the only rounding to a voxel. Lowlands cross sea level.
        const int lowland = 330 + r.land/5 + r.detail/18;
        const int woodland = 540 + r.land/4 + r.detail/10;
        const int dunes = 390 + r.land/6 + std::abs(r.detail)/8;
        const int highland = 820 + r.land/4 + r.ridge/2 + r.detail/9;
        const int height = std::clamp((plains*lowland + forest*woodland + desert*dunes +
                                       peaks*highland)/Unit,-Unit,Unit);
        const int y = w.seaLevel + (height*w.amplitude + (height < 0 ? -Unit/2 : Unit/2))/Unit;
        SurfaceColumn column{};
        column.y = static_cast<std::int16_t>(y);
        column.temperature = Byte(heat - std::max(0,height)/3);
        column.humidity = Byte(rain);
        column.slope = Byte(slope);
        column.biome = static_cast<Biome>(best);
        int remainder = 255;
        for (int i=0; i<4; ++i) {
            column.weights[i] = static_cast<std::uint8_t>(weights[i]*255/Unit);
            remainder -= column.weights[i];
        }
        column.weights[best] += static_cast<std::uint8_t>(remainder);

        const bool volumetric = w.HasCaves();
        const int soil = volumetric ? ShapeVolume(x,z,w,column) : 4;
        const int relative = w.amplitude ? (column.y-w.seaLevel)*Unit/w.amplitude : 0;
        column.elevation = Byte((relative+Unit)/2);
        const int surfaceHeight = volumetric ? relative : height;
        column.top = BlockType::Grass;
        column.subsoil = BlockType::Dirt;
        column.soilDepth = column.biome == Biome::Forest ? 3 : 2;
        if (!soil) {
            column.top = column.subsoil = BlockType::Stone;
            column.soilDepth = 0;
        } else if (w.amplitude && (column.biome == Biome::Desert || column.y <= w.seaLevel+1)) {
            column.top = column.subsoil = BlockType::Sand;
            column.soilDepth = 3;
        } else if (slope > 1480) {
            column.top = column.subsoil = BlockType::Stone;
            column.soilDepth = 0;
        } else if (w.amplitude && (column.biome == Biome::SnowyMountains || surfaceHeight > 1800) &&
                   surfaceHeight > 850 + heat/5) {
            column.top = BlockType::Snow;
            column.soilDepth = 1;
        }
        if (soil) column.soilDepth = std::min(column.soilDepth,static_cast<std::uint8_t>(soil-1));
        return column;
    }

    SurfaceColumn LegacyColumn(int x, int z, const WorldSettings& w) {
        const int y = LegacyHeight(x,z,w)-1;
        const int height = w.amplitude ? (y-w.seaLevel)*Unit/w.amplitude : 0;
        return {static_cast<std::int16_t>(y),128,128,0,2,Biome::Plains,BlockType::Grass,
                BlockType::Dirt,{255,0,0,0},Byte((height+Unit)/2)};
    }
}

namespace Voxels {
    SurfaceColumn VoxelTerrain::Column(int x, int z, const WorldSettings& w) {
        w.Validate();
        if (w.generatorVersion == 1) return LegacyColumn(x,z,w);
        const auto potential = [&](int dx, int dz) {
            return SampleRelief(std::int64_t(x)+dx,std::int64_t(z)+dz,w).Potential();
        };
        return Blend(x,z,w,SampleRelief(x,z,w),potential(1,0)-potential(-1,0),potential(0,1)-potential(0,-1));
    }

    int VoxelTerrain::Height(int x, int z, const WorldSettings& w) {
        return Column(x,z,w).y+1;
    }

    SurfaceTile VoxelTerrain::Columns(ChunkCoord c, const WorldSettings& w) {
        w.Validate();
        constexpr int n = SurfaceTile::Side;
        const auto base = FirstCell(c);
        SurfaceTile tile{c.x,c.z,w};
        // A one-cell border gives the same gradient as a sample in the middle of a large map.
        Relief halo[n+2][n+2];
        if (w.generatorVersion >= WorldSettings::BiomeVersion) {
            for (int i=0; i<n+2; ++i)
                for (int j=0; j<n+2; ++j)
                    halo[i][j] = SampleRelief(std::int64_t(base.x)+i-1,std::int64_t(base.z)+j-1,w);
        }
        for (int i=0; i<n; ++i)
            for (int j=0; j<n; ++j) {
                const int x = base.x+i, z = base.z+j;
                tile.columns[i*n+j] = w.generatorVersion == 1 ? LegacyColumn(x,z,w) :
                    Blend(x,z,w,halo[i+1][j+1],
                          halo[i+2][j+1].Potential()-halo[i][j+1].Potential(),
                          halo[i+1][j+2].Potential()-halo[i+1][j].Potential());
            }
        return tile;
    }

    VoxelChunk::Cells VoxelTerrain::GenerateChunk(ChunkCoord c, const WorldSettings& w,
                                                 std::shared_ptr<const SurfaceTile>& tile) {
        w.Validate();
        if (!tile || tile->chunkX != c.x || tile->chunkZ != c.z || !(tile->world == w))
            tile = std::make_shared<SurfaceTile>(Columns(c,w));
        constexpr int n = VoxelChunk::Size;
        const auto base = FirstCell(c);
        VoxelChunk::Cells cells{};
        for (int lx=0; lx<n; ++lx)
            for (int lz=0; lz<n; ++lz) {
                const auto& column = tile->At(lx,lz);
                if (base.y > column.y || base.y+n-1 < w.minY) continue;
                if (!w.HasCaves()) {
                    for (int ly=0; ly<n; ++ly)
                        cells[(lx*n+ly)*n+lz] = column.Material(base.y+ly,w.minY);
                    continue;
                }
                Volume volume(base.x+lx,base.z+lz,w,column);
                const auto mask = volume.Mask<n>(base.y);
                for (int ly=0; ly<n; ++ly) {
                    const int y = base.y+ly;
                    if (mask & (1u<<ly))
                        cells[(lx*n+ly)*n+lz] = column.Material(y,w.minY);
                }
            }
        if (w.HasFeatures()) {
            TerrainFeatures::PlaceOre(base,*tile,cells);
            // Use the highest rock in the complete column, even in a different
            // Y chunk. Air under a roof stays dry. Edits are applied by GenerationQueue.
            if (w.HasWater() && base.y <= w.seaLevel && base.y+n-1 > w.minY) {
                const int last = std::min(n-1,w.seaLevel-base.y);
                for (int x=0; x<n; ++x)
                    for (int z=0; z<n; ++z) {
                        const int first = std::max(0,tile->At(x,z).y+1-base.y);
                        for (int y=first; y<=last; ++y)
                            cells[(x*n+y)*n+z] = BlockType::Water;
                    }
            }
            TerrainFeatures::PlacePlants(base,*tile,cells);
        }
        return cells;
    }

    VoxelChunk::Cells VoxelTerrain::Generate(ChunkCoord c, const WorldSettings& w) {
        std::shared_ptr<const SurfaceTile> tile;
        return GenerateChunk(c,w,tile);
    }

    void VoxelTerrain::FillChunk(VoxelWorld& world, ChunkCoord c, const WorldSettings& settings) {
        world.Replace(c, VoxelChunk::Pack(Generate(c, settings)));
    }

    void VoxelTerrain::Fill(VoxelWorld& world, const WorldSettings& settings) {
        for (const auto& pair : world.Chunks())
            FillChunk(world, pair.first, settings);
    }
}
