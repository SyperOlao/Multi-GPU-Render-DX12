#include "Voxels/VoxelMesher.h"
#include "Surface.h"
#include "Voxels/MeshScheduler.h"
#include "Voxels/TerrainStream.h"
#include "Rendering/ChunkVisibility.h"
#include "Voxels/VoxelRaycast.h"
#include "Voxels/VoxelTerrain.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string_view>

namespace {
    using namespace Voxels;
    using namespace VoxelTest;
    using Type = BlockType;
    constexpr int n = VoxelChunk::Size;

    void TestPalette() {
        VoxelChunk chunk;
        Check(chunk.Empty() && chunk.IndexBytes() == 0, "Uniform air allocated indices");
        Check(!chunk.SetBlock(-1, 0, 0, Type::Stone), "Accepted out-of-bounds write");
        Check(chunk.GetBlock(n, 0, 0) == Type::Air, "Expected air outside chunk");

        std::array<Type, VoxelChunk::Volume> dense{};
        auto write = [&](int i, Type type) {
            const bool changed = chunk.SetBlock(i / (n*n), i / n % n, i % n, type);
            Check(changed == (dense[i] != type), "Unexpected change flag");
            dense[i] = type;
        };
        auto verify = [&](std::size_t bytes) {
            Check(chunk.IndexBytes() == bytes, "Wrong packed index storage");
            for (int i = 0; i < VoxelChunk::Volume; ++i)
                Check(chunk.GetBlock(i / (n*n), i / n % n, i % n) == dense[i], "Palette lost a cell");
        };

        // Force insertion and removal of slots before other live slots.
        for (int i = 0; i < VoxelChunk::Volume; ++i) write(i, Type::Stone);
        verify(0);
        write(0, Type::Grass);
        verify(512);
        write(7, Type::Dirt);
        write(8, Type::Air);
        verify(1024);
        write(0, Type::Stone);
        write(7, Type::Air);
        verify(512);
        write(7, Type::Stone);
        write(8, Type::Stone);
        verify(0);

        std::mt19937 rng{42};
        for (int i = 0; i < 25000; ++i) {
            const int index = rng() % VoxelChunk::Volume;
            write(index, static_cast<Type>(rng() % 4));
        }
        verify(1024);
        for (int i = 0; i < VoxelChunk::Volume; ++i) write(i, Type::Air);
        verify(0);
        Check(chunk.Empty(), "Last block was not removed");
        std::cout << "Chunk bytes (uniform / two / four): " << sizeof(chunk) << " / "
                  << sizeof(chunk) + 512 << " / " << sizeof(chunk) + 1024 << '\n';
    }

    void Drain(VoxelWorld& world) {
        while (const auto c = world.NextDirty()) world.MarkMeshQueued(*c);
    }

    void TestWorld() {
        const auto address = Locate({-1, -n, -n-1});
        Check(address.chunk.x == -1 && address.chunk.y == -1 && address.chunk.z == -2 &&
              address.local.x == n-1 && address.local.y == 0 && address.local.z == n-1, "Negative coordinates");

        VoxelWorld world{{-1, 0, -1}, {0, 0, 0}};
        world.MarkAllDirty();
        Check(world.DirtyCount() == 4, "Duplicate initial work");
        Drain(world);
        using Stamp = std::chrono::steady_clock::time_point;
        Check(world.Chunks().at({0,0,0}).dirtySince == Stamp{}, "Inactive profiling must skip the clock");
        world.TrackDirtyTime(true);
        Check(!world.SetBlock({n, 0, 0}, Type::Dirt), "Write outside world");
        world.SetBlock({0, 1, 1}, Type::Stone);
        Check(world.DirtyCount() == 2, "Missing neighbor update");
        const auto first = world.Chunks().at({0,0,0}).dirtySince;
        Check(first != Stamp{} && world.Chunks().at({-1,0,0}).dirtySince != Stamp{}, "Dirty timestamps");
        world.SetBlock({1,1,1}, Type::Stone);
        world.SetBlock({1,1,1}, Type::Air);
        Check(world.Chunks().at({0,0,0}).dirtySince == first, "Coalesced edits must keep the original timestamp");
        world.TrackDirtyTime(false);
        Check(world.Neighbors({-1, 0, 0}).GetBlock(n, 1, 1) == Type::Stone, "Missing boundary material");
        const auto hit = Raycast(world, {-4, 1, 1}, {1, 0, 0});
        Check(hit && hit->block.x == 0 && hit->placement && hit->placement->x == -1, "Ray across seam");
        Drain(world);
        world.SetBlock({0, 1, 1}, Type::Grass);
        Check(world.DirtyCount() == 1, "Repaint should only rebuild the owner");
        Check(world.Chunks().at({0,0,0}).dirtySince == Stamp{}, "Next job inherited an old timestamp");
        Drain(world);
        Check(!world.SetBlock({0, 1, 1}, Type::Grass) && !world.NextDirty(), "Redundant rebuild");
        world.SetBlock({0, 1, 1}, Type::Air);
        Check(world.DirtyCount() == 2, "Removing a boundary block must expose adjacent faces");
        Check(!Raycast(world, {-4, 1, 1}, {1, 0, 0}), "Hit removed block");

        VoxelTerrain::Fill(world);
        Drain(world);
        VoxelTerrain::Fill(world);
        Check(!world.NextDirty(), "Identical seed triggered a rebuild");
        std::size_t bytes = 0;
        for (const auto& pair : world.Chunks())
            bytes += sizeof(VoxelChunk) + pair.second.blocks.IndexBytes();
        std::cout << "Terrain storage (packed / dense): " << bytes << " / "
                  << world.Chunks().size() * VoxelChunk::Volume << '\n';
        for (int x = -n; x < n; ++x)
            for (int z = -n; z < n; ++z) {
                const int h = VoxelTerrain::Height(x, z, VoxelTerrain::DefaultSeed);
                Check(h >= 3 && h <= 13, "Unexpected terrain height");
                for (int y = 0; y < n; ++y) {
                    const auto type = world.GetBlock({x, y, z});
                    if (y >= h) Check(type == Type::Air, "Air above surface");
                    else if (y == h-1) Check(type == Type::Grass, "Grass surface");
                    else if (y >= h-3) Check(type == Type::Dirt, "Dirt under grass");
                    else Check(type == Type::Stone, "Stone base");
                }
            }
    }

    // Optional Release measurement, kept outside CTest. Both readers check the same bounds.
    struct DenseChunk {
        Type cells[n][n][n]{};
        __declspec(noinline) Type GetBlock(int x, int y, int z) const {
            if (x < 0 || x >= n || y < 0 || y >= n || z < 0 || z >= n) return Type::Air;
            return cells[x][y][z];
        }
    };

    void Benchmark() {
        VoxelWorld world{{0,0,0}, {0,0,0}};
        VoxelTerrain::Fill(world);
        const auto& packed = world.Chunks().begin()->second.blocks;
        DenseChunk dense;
        for (int x = 0; x < n; ++x)
            for (int y = 0; y < n; ++y)
                for (int z = 0; z < n; ++z)
                    dense.cells[x][y][z] = packed.GetBlock(x,y,z);

        std::vector<Cell> samples;
        std::mt19937 rng{17};
        auto coord = [&] { return static_cast<int>(rng() % n); };
        for (int i = 0; i < VoxelChunk::Volume; ++i)
            samples.push_back({coord(), coord(), coord()});

        using Clock = std::chrono::steady_clock;
        auto measure = [&](const auto& chunk, double& ns) {
            constexpr int repeats = 512;
            unsigned sum = 0;
            const auto start = Clock::now();
            for (int i = 0; i < repeats; ++i)
                for (const Cell p : samples)
                    sum += static_cast<unsigned>(chunk.GetBlock(p.x, p.y, p.z));
            const std::chrono::duration<double, std::nano> elapsed = Clock::now() - start;
            ns = elapsed.count() / (samples.size() * repeats);
            return sum;
        };
        std::array<double, 9> a{}, b{};
        for (int i = -1; i < 9; ++i) {
            const int j = std::max(i, 0); // First pair warms the cache.
            const auto expected = measure(dense, a[j]);
            Check(measure(packed, b[j]) == expected, "Benchmark checksums differ");
        }
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        std::cout << "Median ns/read (dense / palette): " << a[4] << " / " << b[4] << '\n';
    }

    void TestBinary() {
        auto compare = [](const ChunkNeighbors& neighbors) {
            const auto greedy = VoxelMesher::BuildGreedyMeshing(neighbors);
            const auto expected = Faces(greedy, neighbors.center);
            Check(expected == Faces(VoxelMesher::BuildCulling(neighbors), neighbors.center), "Culling differs");
            for (const bool fast : {false,true}) {
                const auto binary = VoxelMesher::BuildBinaryGreedy(neighbors, fast);
                Check(binary.Indices32.size() == greedy.Indices32.size(), "Quad count differs");
                Check(Faces(binary, neighbors.center) == expected, "Binary mesh surface");
            }
        };
        VoxelChunk air, full = Pattern(true), checker = Pattern(false);
        compare({air, &full});
        compare({full});
        compare({full, &full, &full, &full, &full, &full, &full});
        compare({full, &checker, &checker, &checker, &checker, &checker, &checker});
        compare({checker});
        std::mt19937 rng{17};
        for (int i = 0; i < 5; ++i) {
            VoxelChunk::Cells cells{};
            for (auto& cell : cells) cell = static_cast<Type>(rng() % 4);
            const auto random = VoxelChunk::Pack(cells);
            compare({random, &checker, &random, &air, &full, &checker, &random});
        }
        VoxelWorld world{{-3,0,-3},{2,0,2}};
        VoxelTerrain::Fill(world);
        for (const auto& pair : world.Chunks()) compare(world.Neighbors(pair.first));
    }

    void TestVisibility() {
        Common::CameraView camera{};
        camera.view = Matrix::Identity;
        camera.projection = DirectX::XMMatrixPerspectiveFovLH(DirectX::XM_PIDIV2, 1, 1, 100);
        auto frustum = Common::CameraFrustum(camera);
        auto visible = [&](float x, float z) {
            return Common::ChunkVisible(frustum, Matrix::CreateTranslation(x, 0, z));
        };
        Check(visible(0, 0) && visible(-8, 24), "Near plane or center was culled");
        Check(visible(32, 16), "Grazing box must stay visible");
        Check(!visible(33, 16) && !visible(0, -16) && !visible(0, 101), "Outside frustum");
        camera.view = DirectX::XMMatrixLookAtLH(Vector3{32, 0, 0}, Vector3{31,0,0}, Vector3::Up);
        frustum = Common::CameraFrustum(camera);
        Check(visible(0,0) && !visible(48,0), "View transform");
    }

    void TestStreaming() {
        VoxelWorld world{{-1,0,0},{0,0,0}};
        TerrainStream stream;
        VoxelTerrain::Fill(world);
        Check(stream.Edit(world, {-1,0,2}, Type::Air), "Edit before eviction");
        const auto old = world.Revision({-1,0,0});
        const auto kept = world.Revision({0,0,0});
        stream.Move(world, {0,0,0},{1,0,0});
        Check(!world.Revision({-1,0,0}) && world.Revision({0,0,0}) != kept, "Stale neighbor");
        Check(world.DirtyCount() == 2, "Dirty queue contains evicted chunks");
        Drain(world);
        stream.Move(world, {-1,0,0},{0,0,0});
        Check(!world.IsSolid({-1,0,2}) && world.IsSolid({-1,0,3}), "Edit lost after reloading");
        Check(world.Revision({-1,0,0}) > old, "Reused version after reloading");
        for (int x : {-50, 80, -1, 0, 1, -1}) {
            stream.Move(world, {x,0,-1}, {x+2,0,1});
            Check(world.Chunks().size() == 9 && world.DirtyCount() <= 9, "Unbounded residency");
            Drain(world);
        }
        Check(!world.IsSolid({-1,0,2}), "Edit lost after teleport");
        stream.ClearEdits();
        VoxelTerrain::Fill(world);
        Check(world.IsSolid({-1,0,2}), "F8 did not reset the edit");
    }

    void TestScheduler() {
        VoxelWorld world{{0,0,0}, {3,0,0}};
        const auto pattern = Pattern(false);
        for (const auto& pair : world.Chunks()) world.Replace(pair.first, pattern);
        MeshScheduler scheduler;
        auto mode = Common::MeshingMode::Greedy;
        unsigned stale = 0, published = 0;
        auto tick = [&] {
            auto stats = scheduler.Collect(world, [&](ChunkCoord c, std::uint64_t revision,
                                                         GeometryGenerator::MeshData&& mesh) {
                Check(revision && revision == world.Revision(c), "Published stale job");
                const auto ref = mode == Common::MeshingMode::Greedy
                    ? VoxelMesher::BuildGreedyMeshing(world.Neighbors(c))
                    : VoxelMesher::BuildCulling(world.Neighbors(c));
                Check(mesh.Indices32.size() == ref.Indices32.size(), "Worker returned wrong geometry");
                ++published;
            });
            const auto scheduled = scheduler.Schedule(world, mode);
            Check(scheduled <= 4 && stats.finished <= 4 && stats.bytes <= 5*1024*1024, "Frame budget");
            stale += stats.stale;
        };
        auto drain = [&] {
            const auto timeout = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            while (!scheduler.Idle() || world.NextDirty()) {
                Check(std::chrono::steady_clock::now() < timeout, "Worker timeout");
                tick();
                std::this_thread::yield();
            }
        };
        tick();
        scheduler.TrackWorkers(true);
        world.SetBlock({n,0,0}, Type::Air); // Invalidates two already submitted snapshots.
        drain();
        Check(published == 4 && stale == 2, "Missed boundary edit or duplicate result");
        world.MarkAllDirty();
        tick();
        mode = Common::MeshingMode::Culling;
        world.Resize({10,0,0}, {11,0,0});
        VoxelTerrain::Fill(world);
        drain();
        Check(stale == 6 && published == 6, "Eviction did not invalidate queued snapshots");
        const auto sample = scheduler.SampleWorkers();
        Check(sample.count && !sample.active && !sample.queued && !sample.ready, "Queues not drained");
        Check(sample.busyMs > 0 && sample.Utilization() && *sample.Utilization() <= 100.001, "Worker occupancy");
        scheduler.TrackWorkers(false);
        Check(!scheduler.SampleWorkers().Utilization(), "Recording stopped");
    }

    void MeshBenchmark() {
        using Clock = std::chrono::steady_clock;
        std::cout << "scene,method,run,ms,quads\n";
        for (const char* scene : {"F5", "F7", "F8"}) {
            VoxelWorld world{{-3,0,-3},{2,0,2}};
            if (scene[1] == '8') VoxelTerrain::Fill(world);
            else {
                const auto pattern = Pattern(scene[1] == '5');
                for (const auto& pair : world.Chunks()) world.Replace(pair.first, pattern);
            }
            const char* methods[]{"greedy", "binary", "binary_uniform"};
            std::size_t reference = 0;
            for (int run = 0; run <= 9; ++run) {
                for (int j = 0; j < 3; ++j) {
                    const int mode = (j + run) % 3;
                    std::size_t quads = 0;
                    const auto start = Clock::now();
                    for (const auto& pair : world.Chunks()) {
                        const auto neighbors = world.Neighbors(pair.first);
                        const auto mesh = mode == 0 ? VoxelMesher::BuildGreedyMeshing(neighbors)
                                                    : VoxelMesher::BuildBinaryGreedy(neighbors, mode == 2);
                        quads += mesh.Indices32.size() / 6;
                    }
                    const std::chrono::duration<double, std::milli> elapsed = Clock::now() - start;
                    if (!reference) reference = quads;
                    Check(quads == reference, "Benchmark changed quad count");
                    if (run) std::cout << scene << ',' << methods[mode] << ',' << run << ','
                                      << elapsed.count() << ',' << quads << '\n';
                }
            }
        }
    }

    void TestMeshing() {
        VoxelChunk chunk;
        Check(VoxelMesher::BuildGreedyMeshing(chunk).Vertices.empty(), "Empty geometry");
        chunk.SetBlock(1, 1, 1, Type::Grass);
        chunk.SetBlock(1, 1, 2, Type::Grass);
        Check(VoxelMesher::BuildGreedyMeshing(chunk).Indices32.size() == 6 * 6, "Same material failed to merge");
        chunk.SetBlock(1, 1, 2, Type::Stone);
        Check(VoxelMesher::BuildGreedyMeshing(chunk).Indices32.size() == 10 * 6, "Merged distinct materials");
        Check(VoxelMesher::BuildCulling(chunk).Indices32.size() == 10 * 6, "Internal face between materials");

        for (const auto end : {ChunkCoord{1,0,0}, ChunkCoord{0,1,0}, ChunkCoord{0,0,1}, ChunkCoord{1,0,1}}) {
            VoxelWorld world{{0,0,0}, end};
            const auto hi = world.EndCell();
            for (int x = 0; x < hi.x; ++x)
                for (int y = 0; y < hi.y; ++y)
                    for (int z = 0; z < hi.z; ++z)
                        world.SetBlock({x,y,z}, x >= n || y >= n || z >= n ? Type::Dirt : Type::Stone);
            std::size_t culled = 0, merged = 0;
            for (const auto& pair : world.Chunks()) {
                const auto neighbors = world.Neighbors(pair.first);
                const auto simple = VoxelMesher::BuildCulling(neighbors);
                const auto greedy = VoxelMesher::BuildGreedyMeshing(neighbors);
                culled += simple.Indices32.size() / 6;
                merged += greedy.Indices32.size() / 6;
                Check(Faces(simple, neighbors.center) == Faces(greedy, neighbors.center), "Mismatch at seam");
            }
            Check(culled == (world.Chunks().size() == 2 ? 2560 : 4096), "Internal chunk faces");
            Check(merged == (world.Chunks().size() == 2 ? 10 : 16), "Unexpected greedy quad count");
        }

        VoxelWorld terrain{{-1, 0, -1}, {0, 0, 0}};
        VoxelTerrain::Fill(terrain);
        for (const auto& pair : terrain.Chunks()) {
            const auto neighbors = terrain.Neighbors(pair.first);
            Check(Faces(VoxelMesher::BuildCulling(neighbors), neighbors.center) ==
                  Faces(VoxelMesher::BuildGreedyMeshing(neighbors), neighbors.center), "Terrain surfaces differ");
        }
    }
}

int main(int argc, char** argv) {
    try {
        const std::string_view suite = argc == 2 ? argv[1] : "";
        if (suite == "Palette") TestPalette();
        else if (suite == "World") TestWorld();
        else if (suite == "Meshing") TestMeshing();
        else if (suite == "Binary") TestBinary();
        else if (suite == "Visibility") TestVisibility();
        else if (suite == "Streaming") TestStreaming();
        else if (suite == "Scheduler") TestScheduler();
        else if (suite == "MeshBenchmark") { MeshBenchmark(); return 0; }
        else if (suite == "Benchmark") Benchmark();
        else throw std::runtime_error("Unknown VoxelTests suite");
        std::cout << suite << " OK\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
