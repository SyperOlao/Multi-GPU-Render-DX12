#include "Voxels/VoxelMesher.h"
#include "Surface.h"
#include "Voxels/MeshScheduler.h"
#include "Voxels/TerrainStream.h"
#include "App/VoxelOptions.h"
#include "Assets/BlockTiles.h"
#include "Rendering/ChunkVisibility.h"
#include "Voxels/VoxelRaycast.h"
#include "Voxels/VoxelTerrain.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <iostream>
#include <future>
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
        // Same implementation as VoxelChunk, with additional IDs only in this test.
        using Extended = BasicVoxelChunk<17>;
        Extended extended;
        Extended::Cells expected{};
        const auto inspect = [&](int states) {
            const std::size_t bits = states == 1 ? 0 : states <= 2 ? 1 : states <= 4 ? 2 : states <= 16 ? 4 : 8;
            Check(extended.IndexBytes() == bits * Extended::Volume / 8, "Unexpected palette width");
            Check(extended == Extended::Pack(expected), "Incremental palette and Pack differ");
            for (int i = 0; i < Extended::Volume; ++i)
                Check(extended.GetBlock(i / (n*n), i / n % n, i % n) == expected[i], "Repack lost a cell");
        };
        inspect(1);
        for (int id = 16; id >= 1; --id) {
            const int pos = 247 * id;
            expected[pos] = static_cast<Type>(id);
            Check(extended.SetBlock(pos / (n*n), pos / n % n, pos % n, expected[pos]), "Failed to add ID");
            inspect(18-id);
        }
        for (int i = 0; i < Extended::Volume; ++i) {
            expected[i] = static_cast<Type>(i % 17);
            extended.SetBlock(i / (n*n), i / n % n, i % n, expected[i]);
        }
        inspect(17);
        for (int id = 1; id <= 16; ++id) {
            for (int i = id; i < Extended::Volume; i += 17) {
                expected[i] = Type::Air;
                extended.SetBlock(i / (n*n), i / n % n, i % n, Type::Air);
            }
            inspect(17-id);
        }
        Check(extended.Empty() && extended.Uniform(), "Empty extended palette");
        Check(!chunk.SetBlock(0,0,0,static_cast<Type>(BlockCount)), "Unregistered ID accepted");
        dense[0] = static_cast<Type>(255);
        bool rejected = false;
        try { VoxelChunk::Pack(dense); } catch (const std::invalid_argument&) { rejected = true; }
        Check(rejected, "Pack accepted invalid block ID");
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

    void TestMaterials() {
        Check(PlaceableBlocks[0] == Type::Grass && PlaceableBlocks[1] == Type::Dirt &&
              PlaceableBlocks[2] == Type::Stone, "Changed legacy keys");
        Check(PlaceableBlocks.size() == 9 && !Definition(Type::Air).placeable, "Unexpected block list");
        const auto tiles = BuildTiles(false);
        const auto legacy = BuildTiles(true);
        Check(tiles == BuildTiles(false), "Texture generation changed between runs");
        for (const auto& tile : tiles)
            for (const auto& texel : tile) Check(texel[3] == 255, "Missing tile pixels");
        const auto top = TextureLayer(Type::Grass, 1);
        const auto side = TextureLayer(Type::Grass, 0);
        const auto bottom = TextureLayer(Type::Grass, -1);
        Check(tiles[top] != tiles[side] && tiles[side] != tiles[bottom], "Grass face tiles");
        Check(legacy[top] == legacy[side] && legacy[top] == legacy[bottom], "Stage 6 grass changed");
        Check(TextureLayer(Type::Wood, 1) == TextureLayer(Type::Wood, -1) &&
              TextureLayer(Type::Wood, 1) != TextureLayer(Type::Wood, 0), "Wood grain orientation");
        Check(TextureLayer(Type::Snow, -1) == TextureLayer(Type::Dirt, -1), "Shared tile fixture");

        for (const auto owner : PlaceableBlocks) {
            VoxelChunk a;
            a.SetBlock(0,0,0,owner);
            const auto hit = Raycast(a, {-2,0,0}, {1,0,0});
            Check(hit && hit->block.x == 0, "Placeable material cannot be selected");
            for (const auto other : PlaceableBlocks) {
                a.SetBlock(1,0,0,other);
                const bool different = Definition(owner).surface != Definition(other).surface;
                const auto ref = VoxelMesher::BuildCulling(a);
                const auto greedy = VoxelMesher::BuildGreedyMeshing(a);
                const auto binary = VoxelMesher::BuildBinaryGreedy({a});
                Check(ref.Indices32.size()/6 == (different ? 11 : 10), "Wrong interface count");
                Check(greedy.Indices32.size()/6 == (owner == other ? 6 : different ? 11 : 10),
                      "Merged across block types or normals");
                Check(Faces(ref,a) == Faces(greedy,a) && Faces(ref,a) == Faces(binary,a) &&
                      binary.Indices32.size() == greedy.Indices32.size(), "CPU material mismatch");
            }
        }
        Check(VisibleFace(Type::Stone, Type::Water) && !VisibleFace(Type::Water, Type::Stone) &&
              VisibleFace(Type::Leaves,Type::Water) && !VisibleFace(Type::Water,Type::Water), "Visibility order");
        VoxelWorld seam{{-1,0,0},{0,0,0}};
        seam.SetBlock({-1,0,0}, Type::Grass);
        seam.SetBlock({0,0,0}, Type::Stone);
        Drain(seam);
        seam.SetBlock({-1,0,0}, Type::Water);
        Check(seam.DirtyCount() == 2, "Surface class change missed adjacent chunk");
        Check(VoxelMesher::BuildBinaryGreedy(seam.Neighbors({0,0,0})).Indices32.size() == 36,
              "Stone face missing at water seam");
        Check(VoxelMesher::BuildBinaryGreedy(seam.Neighbors({-1,0,0})).Indices32.size() == 30,
              "Water emitted a duplicate face");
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
            for (auto& cell : cells) cell = static_cast<Type>(rng() % BlockCount);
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
        FinishGeneration(stream,world);
        Check(!world.Revision({-1,0,0}) && world.Revision({0,0,0}) != kept, "Stale neighbor");
        Check(world.DirtyCount() == 2, "Dirty queue contains evicted chunks");
        Drain(world);
        stream.Move(world, {-1,0,0},{0,0,0});
        FinishGeneration(stream,world);
        Check(!world.IsSolid({-1,0,2}) && world.IsSolid({-1,0,3}), "Edit lost after reloading");
        Check(world.Revision({-1,0,0}) > old, "Reused version after reloading");
        for (int x : {-50, 80, -1, 0, 1, -1}) {
            stream.Move(world, {x,0,-1}, {x+2,0,1});
            FinishGeneration(stream,world);
            Check(world.Chunks().size() == 9 && world.DirtyCount() <= 9, "Unbounded residency");
            Drain(world);
        }
        Check(!world.IsSolid({-1,0,2}), "Edit lost after teleport");
        stream.ClearEdits();
        VoxelTerrain::Fill(world);
        Check(world.IsSolid({-1,0,2}), "F8 did not reset the edit");
    }

    void TestStreaming3D() {
        auto config = Common::VoxelOptions::Parse("").config;
        TerrainStream stream(config);
        VoxelWorld world{{0,0,0},{0,0,0}};
        stream.Reload(world);
        FinishGeneration(stream,world);
        Check(stream.Window({0,0,0}) == ChunkWindow{{-3,-2,-3},{3,2,3}}, "Default 3D window");
        constexpr std::pair<int,int> route[] = {{-17,-2},{-16,-1},{-1,-1},{0,0},{15,0},{16,1},
                                                {15,0},{0,0},{-1,-1},{-16,-1},{-17,-2}};
        for (const auto& [y,layer] : route) {
            const auto c = Common::CameraChunk({-0.51f,static_cast<float>(y),-0.5f}, {});
            Check(c == ChunkCoord{-1,layer,0}, "Half-cell camera convention");
            Check(ChunkIndex(y) == layer, "Cell and camera disagree on the layer");
            stream.Follow(world, c);
            FinishGeneration(stream,world);
            Check(world.Bounds() == ChunkWindow{{-4,c.y-2,-3},{2,c.y+2,3}} &&
                  world.Chunks().size() == 245, "Missing or duplicate vertical layer");
            Check(world.DirtyCount() <= 245 && stream.Pending() + stream.Cached() <= 322, "Unbounded work");
        }
        stream.Follow(world,{0,-100,0});
        FinishGeneration(stream,world);
        Check(world.Chunks().size() == 147 && world.Bounds().first.y == -4, "Clipped floor");
        stream.Follow(world,{0,-3,0});
        FinishGeneration(stream,world);
        Check(world.Chunks().size() == 196 && world.Bounds().last.y == -1, "Fixed first, moving last");
        stream.Follow(world,{0,100,0});
        FinishGeneration(stream,world);
        Check(world.Chunks().size() == 147 && world.Bounds().last.y == 4, "Clipped ceiling");
        stream.Follow(world,{0,0,0});
        FinishGeneration(stream,world);
        world.MarkAllDirty();
        stream.Follow(world,{1,0,0}, [](ChunkCoord c) { return c.z > 0; });
        FinishGeneration(stream,world);
        for (int i = 0; i < 8; ++i) {
            const auto c = *world.NextDirty();
            const int d = std::abs(c.x-1) + std::abs(c.y) + std::abs(c.z);
            Check(i == 0 ? d == 0 : i < 7 ? d == 1 : c.z > 0 && c.x > 1, "Streaming priority");
            world.MarkMeshQueued(c);
        }
        // Keep the prefetched cell above the tallest possible peak for this profile.
        const Cell ring{5*n, config.world.seaLevel + config.world.amplitude + 1, 0};
        Check(stream.Sample(world, ring).status == CellStatus::Pending && !stream.Sample(world, ring).block,
              "Prefetch treated as air");
        Check(stream.Sample(world, {6*n,n,0}).status == CellStatus::Unloaded &&
              stream.Sample(world, {0,80,0}).status == CellStatus::OutsideWorld, "World limit vs unloaded");
        FinishGeneration(stream,world,true);
        Check(stream.Cached() == 322 && stream.Sample(world, ring).block == Type::Air, "Ready air");
        Check(!stream.Edit(world, ring, Type::Stone), "Edited outside display");
        Check(stream.Follow(world,{2,0,0}) == 0, "Failed to promote preloaded layer");
        Check(stream.Follow(world,{1,0,0}) == 0, "Step back regenerated a layer");
        Check(stream.Follow(world,{30,0,0}) == 245 && stream.Cached() == 0, "Stale ring after jump");

        config.view.radiusXZ = config.view.radiusY = 1;
        config.world.amplitude = 0;
        config.world.seaLevel = 39;
        stream.Open(world, config);
        const ChunkCoord center{};
        stream.Follow(world,center);
        FinishGeneration(stream,world);
        Drain(world);
        const auto faces = [&](ChunkCoord c) {
            const auto neighbors = world.Neighbors(c);
            const auto actual = Faces(VoxelMesher::BuildBinaryGreedy(neighbors), neighbors.center);
            Check(actual == Faces(VoxelMesher::BuildCulling(neighbors), neighbors.center), "Stale mesh seam");
            return actual.size();
        };
        for (ChunkCoord dir : {ChunkCoord{-1,0,0},{1,0,0},{0,-1,0},{0,1,0},{0,0,-1},{0,0,1}}) {
            const auto edge = [](int d) { return d < 0 ? 0 : d > 0 ? n-1 : n/2; };
            const Cell p{edge(dir.x),edge(dir.y),edge(dir.z)};
            Check(stream.Edit(world,p,Type::Air) && world.DirtyCount() == 2, "Remove at seam");
            Check(faces(center) == 5 && faces(dir) == n*n+1, "Missing exposed face");
            Drain(world);
            Check(stream.Edit(world,p,Type::Stone) && world.DirtyCount() == 2, "Restore at seam");
            Check(!faces(center) && faces(dir) == n*n, "Duplicate inner face");
            Drain(world);
            stream.Follow(world,{-dir.x,-dir.y,-dir.z});
            FinishGeneration(stream,world);
            Check(world.Chunks().at(center).dirty && faces(center) == n*n, "Departing neighbor left a hole");
            Drain(world);
            Check(stream.Follow(world,center) == 0 && world.Chunks().at(center).dirty && !faces(center),
                  "Returning neighbor left a wall");
            Drain(world);
        }

        // A two-block pocket across Y=0, viewed from the inside in both directions.
        for (int y : {-1,0}) Check(stream.Edit(world,{1,y,1},Type::Air), "Carve");
        for (int sign : {-1,1}) {
            const auto hit = Raycast(world,{1,-0.25f,1},{0,static_cast<float>(sign),0});
            Check(hit && hit->block.y == (sign == 1 ? 1 : -2) && hit->placement, "Cave ray");
        }
        // Leave snapshots outstanding across both eviction and reuse of the same coordinates.
        MeshScheduler scheduler;
        const auto mode = Common::MeshingMode::Greedy;
        const unsigned oldJobs = scheduler.Schedule(world,mode);
        for (int x : {80,-40,900,0}) stream.Follow(world,{x,x/30,-x});
        FinishGeneration(stream,world);
        Check(!world.IsSolid({1,-1,1}) && !world.IsSolid({1,0,1}), "Lost pocket after teleports");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        std::map<ChunkCoord,std::uint64_t> published;
        unsigned stale = 0;
        while (!scheduler.Idle() || world.NextDirty()) {
            Check(std::chrono::steady_clock::now() < deadline, "3D streaming did not drain");
            scheduler.Schedule(world,mode);
            stale += scheduler.Collect(world,[&](ChunkTicket ticket, GeometryGenerator::MeshData&& mesh) {
                const auto c = ticket.coord;
                Check(world.Version(c) == ticket && published.emplace(c,ticket.revision).second, "Stale or duplicate mesh");
                const auto& blocks = world.Chunks().at(c).blocks;
                Check(Faces(mesh,blocks) == Faces(VoxelMesher::BuildCulling(world.Neighbors(c)),blocks),
                      "Missing or duplicate faces after teleport");
            }).stale;
            std::this_thread::yield();
        }
        Check(oldJobs && stale == oldJobs && published.size() == world.Chunks().size(), "Lost 3D mesh result");
        stream.Follow(world,{0,1,0});
        FinishGeneration(stream,world);
        Check(stream.Sample(world,{1,-1,1}).block == Type::Air, "Eviction dropped a cached edit");
        stream.ClearEdits();
        stream.Reload(world);
        FinishGeneration(stream,world);
        stream.Follow(world,center);
        FinishGeneration(stream,world);
        Check(world.IsSolid({1,-1,1}) && world.IsSolid({1,0,1}), "Reset retained an old ring");

        config.world.minY = -19;
        config.world.maxY = config.world.seaLevel = 6;
        stream.Open(world,config);
        const ChunkCoord distant{2000000,-1,-2000000};
        stream.Follow(world,distant);
        FinishGeneration(stream,world);
        const auto origin = FirstCell(distant);
        const auto pos = Common::RelativePosition(FirstCell({distant.x-1,0,distant.z+1}),origin);
        Check(pos == Vector3{-16,16,16} && Common::CameraChunk({-0.51f,16,15.5f},origin) ==
              ChunkCoord{distant.x-1,0,distant.z+1}, "Far coordinate precision");
        auto top = Raycast(world,{0.51f,50,0},{0,-1,0},origin,&config.world);
        auto bottom = Raycast(world,{-0.51f,-50,0},{0,1,0},origin,&config.world);
        Check(top && top->block.x == origin.x+1 && top->block.y == 6 && !top->placement &&
              bottom && bottom->block.x == origin.x-1 && bottom->block.y == -19 && !bottom->placement,
              "DDA crossed partial chunk limits");
        auto shadow = Common::WindowShadow(world.MinCell(),world.EndCell(),origin);
        Check(shadow.Radius >= 24.f * std::sqrt(3.f) && shadow.Center.y == 7.5f, "3D shadow coverage");
        Common::CameraView camera{};
        camera.view = DirectX::XMMatrixLookAtLH(Vector3{0,40,0}, Vector3::Zero, Vector3::UnitZ);
        camera.projection = DirectX::XMMatrixPerspectiveFovLH(DirectX::XM_PIDIV2, 1, 1, 100);
        const auto frustum = Common::CameraFrustum(camera);
        Check(Common::ChunkVisible(frustum, Matrix::CreateTranslation(pos)) &&
              !Common::ChunkVisible(frustum, Matrix::CreateTranslation(0,48,0)), "Vertical culling");
    }

    void TestSettings() {
        using Common::VoxelOptions;
        const auto invalid = [](auto action) {
            try { action(); }
            catch (const std::invalid_argument&) { return; }
            throw std::runtime_error("Invalid settings were accepted");
        };
        for (auto args : {"--seed", "--seed -1", "--seed 4294967296", "--seed 0x11",
                          "--seed 17a", "--seed 1 --seed 2", "--benchmark --seed 17", "--stage6 --seed 0"})
            invalid([&] { VoxelOptions::Parse(args); });
        Check(VoxelOptions::Parse("--seed 4294967295").config.world.seed == UINT32_MAX, "Seed truncated");
        Check(VoxelOptions::Parse("--seed 0").config.world.seed == 0, "Zero seed lost");
        Check(!VoxelOptions::Parse("--seed random").config.stage6, "Random seed selected legacy mode");
        Check(VoxelOptions::Parse("--benchmark-large --gpu --culling").config.stage6, "Benchmark profile");
        Check(VoxelOptions::Parse("--stage6").config.stage6 && !VoxelOptions::Parse("").config.stage6, "Profiles");
        WorldConfig bad;
        bad.world.generatorVersion = WorldSettings::BiomeVersion + 1;
        invalid([&] { bad.Validate(); });
        bad = {};
        bad.world.noiseStep = 0;
        invalid([&] { (void)VoxelTerrain::Generate({}, bad.world); });
        bad = {};
        bad.world.minY = 9;
        invalid([&] { bad.Validate(); });
        bad = {};
        bad.world.amplitude = 9;
        invalid([&] { bad.Validate(); });
        bad = {};
        bad.view.radiusXZ = -1;
        invalid([&] { bad.Validate(); });
        bad.view.radiusXZ = 8;
        bad.view.radiusY = 4;
        invalid([&] { bad.Validate(); });

        // Compare every cell, independent of chunk visitation and later eviction.
        VoxelWorld world{{-2,0,-2},{1,0,1}};
        std::vector<ChunkCoord> order;
        for (const auto& pair : world.Chunks()) order.push_back(pair.first);
        std::mt19937 rng{2026u};
        std::vector<VoxelChunk::Cells> seedSamples;
        for (const auto seed : {0u, 17u, 3141592653u}) {
            WorldConfig config;
            config.world.seed = seed;
            TerrainStream stream(config);
            std::map<ChunkCoord, VoxelChunk::Cells> original;
            for (const auto c : order) original.emplace(c, VoxelTerrain::Generate(c, config.world));
            const auto& center = original.at({0,0,0});
            Check(std::find(seedSamples.begin(), seedSamples.end(), center) == seedSamples.end(),
                  "Different seeds produced identical terrain");
            seedSamples.push_back(center);
            auto checkCells = [&] {
                for (const auto& [c, cells] : original) {
                    const auto& blocks = world.Chunks().at(c).blocks;
                    for (int x = 0; x < n; ++x)
                        for (int y = 0; y < n; ++y)
                            for (int z = 0; z < n; ++z)
                                Check(blocks.GetBlock(x,y,z) == cells[(x*n+y)*n+z], "Changed terrain cell");
                }
            };
            for (int pass = 0; pass < 3; ++pass) {
                if (pass == 1) std::reverse(order.begin(), order.end());
                if (pass == 2) std::shuffle(order.begin(), order.end(), rng);
                for (const auto c : order) VoxelTerrain::FillChunk(world, c, config.world);
                checkCells();
            }
            std::sort(order.begin(), order.end());
            stream.Move(world, {50,0,50}, {51,0,51});
            stream.Move(world, {-2,0,-2}, {1,0,1});
            FinishGeneration(stream,world);
            checkCells();
        }

        WorldConfig a, b;
        b.world.seed = 0;
        TerrainStream stream(a);
        stream.Reload(world);
        FinishGeneration(stream,world);
        const Cell edit{-1,0,0};
        Check(stream.Edit(world, edit, Type::Air), "Edit rejected");
        Drain(world);
        stream.Reload(world);
        FinishGeneration(stream,world);
        Check(!world.NextDirty() && !world.IsSolid(edit), "F8 rebuilt the unchanged edited world");
        stream.Open(world, b);
        FinishGeneration(stream,world);
        Check(world.IsSolid(edit), "Seed inherited another world's removal");
        Check(stream.Edit(world, edit, Type::Grass), "Repaint rejected");
        stream.Open(world, a);
        FinishGeneration(stream,world);
        Check(!world.IsSolid(edit), "Original edit lost");
        a.view.radiusXZ = 1;
        stream.Open(world, a);
        FinishGeneration(stream,world);
        for (const auto pos : {9, 0}) {
            const auto [first,last] = stream.Window({pos, 0, pos});
            stream.Move(world, first, last);
            FinishGeneration(stream,world);
            Check(world.Chunks().size() == 9, "Horizontal radius ignored");
        }
        Check(!world.IsSolid(edit), "Resize lost an edit");
        invalid([&] { stream.Open(world, bad); });
        Check(stream.Config().world == a.world && !world.IsSolid(edit), "Failed open mutated active world");
        stream.ClearEdits();
        stream.Reload(world);
        FinishGeneration(stream,world);
        Check(world.IsSolid(edit), "Explicit reset failed");
        stream.Open(world, b);
        FinishGeneration(stream,world);
        Check(world.GetBlock(edit) == Type::Grass, "Reset affected another world");

        // Below-zero sea level and an unaligned lower boundary.
        b.world.minY = -20;
        b.world.maxY = 8;
        b.world.seaLevel = -2;
        b.world.amplitude = 0;
        b.world.noiseStep = 19;
        b.view.radiusY = 2;
        stream.Open(world, b);
        FinishGeneration(stream,world);
        const auto [low,high] = stream.Window({-1, -1, 0});
        Check(low.y == -2 && high.y == 0, "Vertical window not clipped to Y bounds");
        stream.Move(world, {-1,-2,0}, {0,0,0});
        FinishGeneration(stream,world);
        Check(world.GetBlock({-1,-2,0}) == Type::Grass && !world.IsSolid({-1,-1,0}), "Negative surface");
        Check(world.IsSolid({0,-20,0}) && !world.IsSolid({0,-21,0}), "Floor clipping");
        Check(!stream.Edit(world, {0,-21,0}, Type::Grass) && !stream.Edit(world, {0,9,0}, Type::Grass),
              "Edit outside Y bounds");
        const auto sample = [&](NoiseDomain domain) { return b.world.Sample(domain, -5, 0, 3); };
        std::array<std::uint32_t, 4> domains{sample(NoiseDomain::Terrain), sample(NoiseDomain::Climate),
                                            sample(NoiseDomain::Caves), sample(NoiseDomain::Plants)};
        std::sort(domains.begin(), domains.end());
        Check(std::adjacent_find(domains.begin(), domains.end()) == domains.end(), "Shared noise domain");

        TerrainStream legacy(VoxelOptions::Parse("--stage6").config);
        for (const int radius : {1, 3}) {
            VoxelWorld fixed{{-radius,0,-radius},{radius-1,0,radius-1}};
            legacy.Reload(fixed);
            FinishGeneration(legacy,fixed);
            Check(legacy.Edit(fixed, edit, Type::Air), "Stage 6 edit failed");
            legacy.Reload(fixed);
            FinishGeneration(legacy,fixed);
            Check(fixed.IsSolid(edit), "Stage 6 F8 did not reset");
            std::size_t quads = 0;
            for (const auto& pair : fixed.Chunks())
                quads += VoxelMesher::BuildBinaryGreedy(fixed.Neighbors(pair.first)).Indices32.size()/6;
            Check(quads == (radius == 1 ? 562 : 5699), "Stage 6 geometry changed");
        }
    }

    void TestBiomes() {
        auto config = Common::VoxelOptions::Parse("--seed 17").config;
        const auto w = config.world;
        Check(w.generatorVersion == 2 && Common::VoxelOptions::Parse("--stage6").config.world.generatorVersion == 1,
              "Generator profiles");
        struct Waypoint {
            int x, z, y;
            Biome biome;
            Type material;
            int heat, rain;
        };
        constexpr Waypoint route[]{
            {-32,-16, 9,Biome::Desert,Type::Sand,172,50},
            {-16, 28,10,Biome::Forest,Type::Grass,145,171},
            { 16, 12,11,Biome::Plains,Type::Grass,126,115},
            { 32, 24,23,Biome::SnowyMountains,Type::Snow,57,93}
        };
        for (const auto& p : route) {
            const auto s = VoxelTerrain::Column(p.x,p.z,w);
            Check(s.y == p.y && s.biome == p.biome && s.top == p.material &&
                  s.temperature == p.heat && s.humidity == p.rain, "Reference biome route changed");
            Check(s.Material(p.y+1,w.minY) == Type::Air &&
                  s.Material(p.y-1,w.minY) == s.subsoil &&
                  s.Material(p.y-s.soilDepth-1,w.minY) == Type::Stone, "Soil profile");
            Check(s.DebugValue() == (s.elevation | (std::uint32_t(p.heat)<<8) |
                  (std::uint32_t(p.rain)<<16) | (std::uint32_t(p.biome)<<24)), "Debug channel packing");
        }

        // Build a contiguous 96x96 reference without chunk boundaries. Compare it
        // to independent one-cell halos and every block in four vertical layers.
        constexpr int side = 6*n, half = side/2;
        std::vector<SurfaceColumn> reference;
        reference.reserve(side*side);
        unsigned blended = 0, coasts = 0, cliffs = 0;
        for (int x=-half; x<half; ++x)
            for (int z=-half; z<half; ++z) {
                const auto s = VoxelTerrain::Column(x,z,w);
                int weight = 0;
                for (auto v : s.weights) weight += v;
                Check(weight == 255 && s.y >= w.minY && s.y <= w.maxY, "Invalid biome mixture");
                if (*std::max_element(s.weights.begin(),s.weights.end()) < 200) ++blended;
                if (s.y <= w.seaLevel && s.top == Type::Sand) ++coasts;
                if (s.top == Type::Stone) ++cliffs;
                reference.push_back(s);
            }
        Check(blended && coasts && cliffs, "Missing transitions, shoreline or exposed stone");
        for (int cx=-3; cx<3; ++cx)
            for (int cz=-3; cz<3; ++cz) {
                const auto tile = VoxelTerrain::Columns({cx,0,cz},w);
                for (int cy : {1,-1,2,0}) {
                    const auto cells = VoxelTerrain::Generate({cx,cy,cz},w);
                    for (int i=0; i<n; ++i)
                        for (int j=0; j<n; ++j) {
                            const int x = cx*n+i, z = cz*n+j;
                            const auto& expected = reference[(x+half)*side+z+half];
                            const auto& actual = tile.At(i,j);
                            Check(actual.y == expected.y && actual.weights == expected.weights &&
                                  actual.DebugValue() == expected.DebugValue() && actual.slope == expected.slope &&
                                  actual.top == expected.top && actual.subsoil == expected.subsoil &&
                                  actual.soilDepth == expected.soilDepth, "Column changed at tile border");
                            for (int k=0; k<n; ++k)
                                Check(cells[(i*n+k)*n+j] == expected.Material(cy*n+k,w.minY),
                                      "Whole map and chunk materials differ");
                        }
                }
            }

        auto changed = w;
        changed.seed = 123456789;
        Check(VoxelTerrain::Generate({},changed) != VoxelTerrain::Generate({},w), "Seed ignored");
        changed = w;
        changed.noiseStep = 5;
        Check(VoxelTerrain::Generate({},changed) != VoxelTerrain::Generate({},w), "Frequency ignored");
        changed = w;
        changed.amplitude = 0;
        changed.seaLevel = -17;
        Check(VoxelTerrain::Height(-16,-1,changed) == -16 &&
              VoxelTerrain::Column(0,0,changed).elevation == 128, "Flat negative world");
        for (int step : {2,256}) {
            changed = w;
            changed.noiseStep = step;
            changed.minY = -2048;
            changed.maxY = 2047;
            changed.seaLevel = 0;
            changed.amplitude = 2047;
            for (int x : {INT_MIN, -32000001, 32000000, INT_MAX}) {
                const auto [c,p] = Locate({x,0,x});
                const auto tile = VoxelTerrain::Columns(c,changed);
                Check(tile.At(p.x,p.z).y+1 == VoxelTerrain::Height(x,x,changed), "Distant halo overflow");
            }
        }

        config.view.radiusXZ = config.view.radiusY = 1;
        VoxelWorld world{{0,0,0},{0,0,0}};
        TerrainStream stream(config);
        stream.Reload(world);
        for (const auto& p : route) {
            const Cell point{p.x,p.y,p.z};
            const auto [c,local] = Locate(point);
            stream.Follow(world,c);
            FinishGeneration(stream,world,true);
            const auto tile = stream.Columns(c);
            Check(tile && tile->At(local.x,local.z).biome == p.biome &&
                  tile == stream.Columns({c.x,c.y+1,c.z}) && stream.SurfaceCount() == 25, "Tile reuse or eviction");
            Check(world.GetBlock(point) == p.material, "Async surface mismatch");
        }
        const Cell edit{32,23,24};
        Check(stream.Edit(world,edit,Type::Ore), "Biome edit");
        auto old = config;
        old.world.generatorVersion = 1;
        stream.Open(world,old);
        FinishGeneration(stream,world,true);
        Check(world.GetBlock(edit) != Type::Ore, "Edit leaked into generator 1");
        stream.Open(world,config);
        FinishGeneration(stream,world,true);
        Check(world.GetBlock(edit) == Type::Ore && stream.Columns(Locate(edit).chunk)->At(0,8).top == Type::Snow,
              "Edit or generated column lost after version switch");
    }

    void TestGeneration() {
        using namespace std::chrono_literals;
        const auto owner = std::this_thread::get_id();
        auto config = Common::VoxelOptions::Parse("").config;
        config.view.radiusXZ = config.view.radiusY = 1;
        Check(!UploadBudget::Full(8,10*1024*1024) && UploadBudget::Full(9,0) &&
              UploadBudget::Full(0,10*1024*1024+1), "Upload pressure limits");

        // A single worker blocks only its first snapshot. No timing assumption about
        // worker completion or the order in which the owner and worker are scheduled.
        enum class Change { Evict, Revise, SwitchWorld, Reset };
        for (auto change : {Change::Evict,Change::Revise,Change::SwitchWorld,Change::Reset}) {
            std::promise<ChunkCoord> entered;
            auto first = entered.get_future();
            std::promise<void> release;
            auto gate = release.get_future();
            std::vector<ChunkCoord> visits;
            TerrainStream stream(config,[&](ChunkCoord c, const WorldSettings& settings,
                                            std::shared_ptr<const SurfaceTile>& surface) {
                Check(std::this_thread::get_id() != owner, "Generated blocks on the frame thread");
                visits.push_back(c);
                if (visits.size() == 1) {
                    entered.set_value(c);
                    if (gate.wait_for(5s) != std::future_status::ready)
                        throw std::runtime_error("Owner waited for the blocked worker");
                }
                return VoxelTerrain::GenerateChunk(c,settings,surface);
            },1);
            VoxelWorld world{{0,0,0},{0,0,0}};
            const ChunkCoord center{};
            const Cell edit{1,0,1};
            stream.Reload(world);
            stream.Follow(world,center);
            Check(stream.Pending() == 125 && stream.ActivePending() == 27 && !world.NextDirty(),
                  "Pending terrain reached the mesher");
            Check(!stream.Pump(world,true).started && !stream.InFlight(), "Started under upload pressure");
            Check(stream.Pump(world).started == TerrainStream::StartsPerFrame, "Missing generation work");
            Check(first.wait_for(2s) == std::future_status::ready && first.get() == center, "Camera chunk priority");
            const auto prior = world.Version(center);
            const auto start = std::chrono::steady_clock::now();
            if (change == Change::Evict) {
                stream.Follow(world,{40,1,-20});
                Check(stream.InFlight() == 1 && !world.Revision(center), "Queued work survived teleport");
                stream.Follow(world,center);
                Check(world.Version(center).generation != prior.generation, "Coordinate reused its generation");
            } else if (change == Change::SwitchWorld) {
                auto other = config;
                ++other.world.seed;
                stream.Open(world,other);
                stream.Follow(world,center);
                Check(world.WorldId() != prior.world, "World identity was reused");
            } else if (change == Change::Reset) {
                stream.ClearEdits();
                stream.Reload(world);
                stream.Follow(world,center);
            }
            Check(stream.Edit(world,edit,Type::Snow), "Pending edit rejected");
            stream.Pump(world);
            Check(stream.Edit(world,edit,Type::Air) && !stream.Edit(world,edit,Type::Air),
                  "Lost removal or duplicate edit");
            const auto pending = stream.Pending();
            for (int i=0; i<10; ++i) {
                stream.Follow(world,center);
                stream.Pump(world);
                Check(stream.Pending() == pending && stream.InFlight() <= GenerationQueue::MaxJobs,
                      "Duplicate request or unbounded queue");
            }
            Check(std::chrono::steady_clock::now() - start < 2s && !world.NextDirty() &&
                  stream.Sample(world,edit).status == CellStatus::Pending, "Frame stalled or read a placeholder");
            release.set_value();
            const auto stale = FinishGeneration(stream,world,true);
            Check(stale == 1 && stream.Idle() && !stream.ActivePending() && stream.Cached() == 98,
                  "Late generation accepted or work stranded");
            Check(visits.size() == 126 && visits[1] == center, "Edited chunk priority or duplicate build");
            Check(!world.IsSolid(edit) && world.IsSolid({2,0,1}) && world.NextDirty() == center,
                  "Old snapshot replaced the edit or mesh priority lost");
            for (const auto& [c,state] : world.Chunks()) {
                auto expected = VoxelTerrain::Generate(c,stream.Config().world);
                if (c == center) expected[n*n+1] = Type::Air;
                Check(state.blocks == VoxelChunk::Pack(expected) && !state.loading, "Wrong world or lost edit");
            }
            if (change == Change::SwitchWorld) {
                stream.Open(world,config);
                FinishGeneration(stream,world,true);
                Check(world.IsSolid(edit), "Edit leaked into another world");
            }
        }

        // A ready chunk on the edge waits for its incoming neighbor. An edit
        // elsewhere in the window can still bypass background rebuilds.
        TerrainStream stream(config);
        VoxelWorld world{{-1,0,0},{1,0,0}};
        stream.Reload(world);
        FinishGeneration(stream,world);
        world.MarkAllDirty();
        stream.Move(world,{-1,0,0},{2,0,0});
        Check(!Raycast(world,{40,0,1},{-1,0,0}), "Picked through a pending chunk");
        Check(stream.Edit(world,{1,0,1},Type::Air) && world.NextDirty() == ChunkCoord{},
              "Ready edit did not take priority");
        Drain(world);
        Check(world.DirtyCount() == 2 && !world.NextDirty(), "Meshed against unknown neighbor");
        FinishGeneration(stream,world,true);
        Drain(world);
        Check(Raycast(world,{40,0,1},{-1,0,0}).has_value(), "Ready layer still blocks picking");
        Check(!world.DirtyCount(), "Seam never became eligible");
    }

    void TestScheduler() {
        VoxelWorld world{{0,0,0}, {3,0,0}};
        const auto pattern = Pattern(false);
        for (const auto& pair : world.Chunks()) world.Replace(pair.first, pattern);
        MeshScheduler scheduler;
        auto mode = Common::MeshingMode::Greedy;
        unsigned stale = 0, published = 0;
        auto tick = [&] {
            auto stats = scheduler.Collect(world, [&](ChunkTicket ticket, GeometryGenerator::MeshData&& mesh) {
                const auto c = ticket.coord;
                Check(ticket.revision && world.Version(c) == ticket, "Published stale job");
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
        else if (suite == "Materials") TestMaterials();
        else if (suite == "World") TestWorld();
        else if (suite == "Meshing") TestMeshing();
        else if (suite == "Binary") TestBinary();
        else if (suite == "Visibility") TestVisibility();
        else if (suite == "Streaming") TestStreaming();
        else if (suite == "Streaming3D") TestStreaming3D();
        else if (suite == "Settings") TestSettings();
        else if (suite == "Scheduler") TestScheduler();
        else if (suite == "Generation") TestGeneration();
        else if (suite == "Biomes") TestBiomes();
        else if (suite == "MeshBenchmark") { MeshBenchmark(); return 0; }
        else if (suite == "Benchmark") Benchmark();
        else throw std::runtime_error("Unknown VoxelTests suite");
        std::cout << suite << " OK\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
