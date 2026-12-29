//
// Created by SyperOlao on 17.12.2026.
//

#include "VoxelTerrain.h"

#include <algorithm>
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
        const int relative = w.amplitude ? (y-w.seaLevel)*Unit/w.amplitude : 0;
        column.elevation = Byte((relative+Unit)/2);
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

        column.top = BlockType::Grass;
        column.subsoil = BlockType::Dirt;
        column.soilDepth = column.biome == Biome::Forest ? 3 : 2;
        if (w.amplitude && (column.biome == Biome::Desert || y <= w.seaLevel+1)) {
            column.top = column.subsoil = BlockType::Sand;
            column.soilDepth = 3;
        } else if (slope > 1480) {
            column.top = column.subsoil = BlockType::Stone;
            column.soilDepth = 0;
        } else if (w.amplitude && (column.biome == Biome::SnowyMountains || height > 1800) &&
                   height > 850 + heat/5) {
            column.top = BlockType::Snow;
            column.soilDepth = 1;
        }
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
        if (w.generatorVersion == WorldSettings::BiomeVersion) {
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
        const int y = FirstCell(c).y;
        VoxelChunk::Cells cells{};
        for (int lx=0; lx<n; ++lx)
            for (int lz=0; lz<n; ++lz) {
                const auto& column = tile->At(lx,lz);
                for (int ly=0; ly<n; ++ly)
                    cells[(lx*n+ly)*n+lz] = column.Material(y+ly,w.minY);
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
