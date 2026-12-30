#include "Voxels/VoxelMesher.h"
#include "Surface.h"
#include "Controllers/Camera/VoxelCameraController.h"
#include "KeyboardDevice.h"
#include "Mousepad.h"
#include "Transform.h"
#include "GameObject.h"
#include "Voxels/MeshScheduler.h"
#include "Voxels/TerrainStream.h"
#include "App/VoxelOptions.h"
#include "Assets/BlockTiles.h"
#include "Rendering/ChunkVisibility.h"
#include "Rendering/WaterSurface.h"
#include "Voxels/VoxelRaycast.h"
#include "Voxels/VoxelTerrain.h"
#include "Voxels/Weather.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <iostream>
#include <future>
#include <random>
#include <stdexcept>
#include <string_view>

namespace VoxelTest { void TestSaves(); void TestLod(); }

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
        write(0,Type::Water);
        verify(512);
        write(0,Type::Air);
        write(1,Type::Stone);
        write(2,Type::Grass);
        write(3,Type::Water);
        Check(chunk==VoxelChunk::Pack(dense),"Appending water remapped the solid palette");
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
        // A pending layer blocks itself and its neighbor, but not the rest of the queue.
        VoxelWorld line{{0,0,0},{4,0,0}};
        line.SetLoading({0,0,0},true);
        line.MarkMeshQueued({2,0,0});
        line.MarkMeshQueued({3,0,0});
        line.PrioritizeEdit({4*n+1,1,1});
        line.MarkMeshQueued({4,0,0});
        Check(!line.NextDirty() && line.DirtyCount()==2, "Meshed through a loading neighbor");
        line.SetLoading({0,0,0},false);
        line.MarkMeshQueued({0,0,0});
        line.MarkMeshQueued({1,0,0});
        Check(!line.DirtyCount(), "Ready chunks were skipped after a layer finished");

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
        for (const auto& layer : tiles)
            Check(TileSide == 512 && layer.size() == TileSide*TileSide, "Expected HD block texture");
        unsigned holes = 0;
        for (unsigned i=0; i<TileCount; ++i)
            for (const auto& texel : tiles[i]) {
                if (i == unsigned(Tile::Water)) Check(texel[3] > 0 && texel[3] < 255, "Water opacity");
                else if (i == unsigned(Tile::Leaves) && !texel[3]) ++holes;
                else Check(texel[3] == 255, "Missing tile pixels");
            }
        Check(holes && holes < TileSide*TileSide/2, "Leaf mask has no gaps or no canopy");
        const auto top = TextureLayer(Type::Grass, 1);
        const auto side = TextureLayer(Type::Grass, 0);
        const auto bottom = TextureLayer(Type::Grass, -1);
        Check(tiles[top] != tiles[side] && tiles[side] != tiles[bottom], "Grass face tiles");
        Check(tiles[bottom] == tiles[unsigned(Tile::Dirt)], "Missing soil under grass");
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
            auto solid = VoxelMesher::BuildBinaryGreedy(neighbors);
            auto water = SurfaceRanges::Partition(solid).water;
            auto dynamic = VoxelMesher::BuildWater(neighbors);
            std::sort(water.begin(),water.end());
            std::sort(dynamic.begin(),dynamic.end());
            Check(water==dynamic,"Dynamic and static water surfaces differ");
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

    void TestCamera() {
        VoxelCameraController controls;
        VoxelLookInput look;
        Mousepad mouse;
        KeyboardDevice keys;
        GameObject camera("MainCamera");
        auto& tr=*camera.GetTransform();
        const auto packet=[&](int x,int y,bool absolute=false) {
            RAWINPUT raw{};
            raw.header.dwType=RIM_TYPEMOUSE;
            raw.data.mouse.usFlags=absolute ? MOUSE_MOVE_ABSOLUTE : MOUSE_MOVE_RELATIVE;
            raw.data.mouse.lLastX=x;
            raw.data.mouse.lLastY=y;
            look.Push(mouse,raw);
        };
        const auto tick=[&](float dt) { controls.ApplyInput(tr,keys,mouse,dt); };
        const auto reset=[&] {
            tr.SetEulerRotate({0,0,0});
            tr.SetPosition(Vector3::Zero);
            tr.Update();
        };
        for (const float dt : {1.f/240,1.f/60,1.f/30,1.f/20,.3f}) {
            reset();
            packet(0,-100);
            mouse.OnRightPressed(0,0);
            for (int i=0;i<10;++i) packet(10,5);
            mouse.OnRightReleased(0,0);
            packet(-50,50);
            tick(dt);
            const auto view=tr.GetEulerAngels();
            Check(std::abs(view.x+4.5f)<.001f && std::abs(view.y-9.f)<.001f,
                  "Mouse response depended on frame duration or final button state");
            Check(tr.GetForwardVector().y<-.07f,"View used the previous frame's orientation");
            tick(dt);
            Check(tr.GetEulerAngels()==view,"Camera rotated without input");
        }

        reset();
        mouse.OnRightPressed(0,0);
        packet(30000,45000,true);
        tick(.016f);
        Check(tr.GetEulerAngels()==Vector3::Zero,"First absolute mouse event rotated camera");
        packet(30000,46000,true);
        tick(.016f);
        Check(tr.GetEulerAngels().x<0 && tr.GetEulerAngels().x>-12,"Absolute motion was not converted to a delta");
        look.Reset();
        packet(1000,1000,true);
        packet(0,32767);
        const auto before=tr.GetEulerAngels();
        tick(.016f);
        Check(tr.GetEulerAngels()==before,"Recapture or a discontinuity moved camera");

        reset();
        for (int i=0;i<100;++i) { packet(200,-150); tick(.016f); }
        Check(tr.GetEulerAngels().x==89 && std::abs(tr.GetEulerAngels().y)<=180 &&
              tr.GetUpVector().y>0,"Camera flipped over the pole");
        packet(0,10);
        tick(.016f);
        Check(tr.GetEulerAngels().x<89,"Blocked input accumulated beyond the pitch stop");
        const auto restored=VoxelCameraController::Upright({-460,725,0});
        Check(restored.x==-80 && restored.y==-175 && restored.z==0,"Inverted save was not leveled");

        keys.OnKeyPressed(VK_SPACE);
        tick(.016f);
        const auto up=tr.GetWorldPosition();
        Check(up.y>0 && up.x==0 && up.z==0,"Vertical flight followed camera tilt");
        keys.OnKeyReleased(VK_SPACE);
        tick(.25f);
        Check(tr.GetWorldPosition()==up,"Camera drifted after key release");

        const auto fly=[&](int frames,bool diagonal) {
            reset();
            keys.OnKeyPressed('W');
            if (diagonal) keys.OnKeyPressed('D');
            for (int i=0;i<frames;++i) tick(1.f/frames);
            keys=KeyboardDevice{};
            tick(.01f);
            return tr.GetWorldPosition().Length();
        };
        const float at30=fly(30,false), at240=fly(240,true);
        Check(at30>14 && at30<15 && std::abs(at30-at240)<.001f,"Flight speed depends on FPS or diagonal");
        reset();
        keys.OnKeyPressed('W');
        keys.OnKeyPressed(VK_SHIFT);
        tick(.5f);
        Check(tr.GetWorldPosition().Length()<3.01f,"Hitch teleported camera");
    }

    void TestVisibility() {
        const auto config=Common::VoxelOptions::Parse("--seed 17").config;
        const auto sky=Common::StreamingCenter({-3,40,9},config);
        const auto floor=Common::StreamingCenter({-3,-40,9},config);
        Check(sky.x==-3 && sky.z==9 && sky.y-config.view.radiusY<=ChunkIndex(config.world.seaLevel)
              && sky.y+config.view.radiusY==ChunkIndex(config.world.maxY)
              && floor.y-config.view.radiusY==ChunkIndex(config.world.minY),"Clipped flight window");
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

        VoxelWorld moving{{-1,0,0},{1,0,0}};
        moving.KeepSideBorders(true);
        moving.SetBlock({-1,2,1},Type::Stone);
        moving.SetBlock({0,2,1},Type::Stone);
        Drain(moving);
        const auto center=moving.Version({});
        moving.Resize({0,0,0},{2,0,0});
        Check(moving.Version({})==center && moving.GetBlock({-1,2,1})==Type::Air &&
              moving.Neighbors({}).GetBlock(-1,2,1)==Type::Stone,
              "Outgoing occluder leaked into gameplay or forced a remesh");
        moving.Resize({-1,0,0},{1,0,0});
        Check(moving.Version({})==center && moving.GetBlock({-1,2,1})==Type::Stone,
              "Reentering the border invalidated a matching seam");
        moving.Resize({0,0,0},{2,0,0});
        moving.KeepSideBorders(false);
        Check(!(moving.Version({})==center) && moving.Neighbors({}).GetBlock(-1,2,1)==Type::Air,
              "Returning to fixed bounds retained a hidden face");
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
        // Keep the prefetched cell above the tallest possible crown.
        const Cell ring{5*n, 3*n-1, 0};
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
        // The seam fixture starts with a solid volume for manual excavation.
        config.world.generatorVersion = WorldSettings::BiomeVersion;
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

        // Change distance several times at the same camera position, including mid-generation.
        const auto generation = world.Version(center).generation;
        const auto resize = [&](int xz, int y) {
            auto next = config;
            next.view.radiusXZ = xz;
            next.view.radiusY = y;
            stream.UpdateView(next);
            stream.Follow(world,center);
            Check(world.Chunks().size() == ViewSettings::WindowSize(stream.Plan().radius,y) &&
                  world.Version(center).generation == generation, "Distance change rebuilt the center or missed a layer");
        };
        resize(0,0);
        resize(8,2);
        Check(world.Chunks().size() == 1445, "Large window was clipped");
        FinishGeneration(stream,world);
        resize(128,4);
        Check(stream.Window(center)==ChunkWindow{{-128,-4,-128},{128,4,128}} &&
              stream.Plan().radius<128 && !stream.Plan().prefetch && stream.Plan().reserve.Fits(stream.Budget().limit),
              "Memory cap did not protect the maximum requested window");
        // The extra prefetch ring and the exclusive end must fit in signed cell coordinates.
        const auto edgeCamera = Common::CameraChunk(Vector3::Zero, {INT_MIN,0,INT_MAX});
        const auto outer = stream.Window(edgeCamera, 1);
        Check(outer.first.x > INT_MIN/n && outer.last.z < INT_MAX/n, "Camera left no margin for prefetch");
        stream.Pump(world,false);
        resize(1,1);
        FinishGeneration(stream,world,true);
        Check(!world.IsSolid({1,-1,1}) && !world.IsSolid({1,0,1}) && stream.Cached() == 98,
              "Changing distance lost edits or left an obsolete prefetch ring");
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
        invalid([&] { VoxelOptions::Parse("--generator"); });
        invalid([&] { VoxelOptions::Parse("--generator invalid"); });
        const auto mixed = VoxelOptions::Parse("--generator gpu --cpu --culling");
        Check(!mixed.gpu && mixed.gpuGeneration && mixed.mode==Common::MeshingMode::Culling &&
              !VoxelOptions::Parse("--gpu --generator cpu").gpuGeneration &&
              !VoxelOptions::Parse("--stage6").gpuGeneration, "Independent generator selection");
        Check(VoxelOptions::Parse("--seed 4294967295").config.world.seed == UINT32_MAX, "Seed truncated");
        Check(VoxelOptions::Parse("--seed 0").config.world.seed == 0, "Zero seed lost");
        Check(!VoxelOptions::Parse("--seed random").config.stage6, "Random seed selected legacy mode");
        Check(VoxelOptions::Parse("--benchmark-large --gpu --culling").config.stage6, "Benchmark profile");
        Check(VoxelOptions::Parse("").gpu && !VoxelOptions::Parse("--cpu").gpu &&
              !VoxelOptions::Parse("--benchmark").gpu && VoxelOptions::Parse("--benchmark --gpu").gpu &&
              !VoxelOptions::Parse("--stage6").gpu, "Mesher defaults or override");
        Check(VoxelOptions::Parse("--stage6").config.stage6 && !VoxelOptions::Parse("").config.stage6, "Profiles");
        WorldConfig bad;
        bad.world.generatorVersion = WorldSettings::WaterVersion + 1;
        invalid([&] { bad.Validate(); });
        for (auto field : {&WorldSettings::caveDepth,&WorldSettings::tunnelWidth,&WorldSettings::entrancePercent}) {
            auto options = VoxelOptions::Parse("").config;
            for (int value : {-1,101}) {
                options.world.*field = value;
                invalid([&] { options.Validate(); });
            }
        }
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
        bad.view.radiusY = ViewSettings::MaxRadiusY+1;
        invalid([&] { bad.Validate(); });
        for (int y = 0; y <= ViewSettings::MaxRadiusY; ++y) {
            ViewSettings view;
            view.radiusY = y;
            view.radiusXZ = ViewSettings::MaxRadiusXZ;
            view.Validate();
            ++view.radiusXZ;
            invalid([&] { view.Validate(); });
        }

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
        config.world.generatorVersion = WorldSettings::BiomeVersion;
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

    void TestCaves() {
        auto config = Common::VoxelOptions::Parse("--seed 17").config;
        config.world.generatorVersion = WorldSettings::CaveVersion;
        const auto w = config.world;
        Check(w.generatorVersion == 3, "Cave generator version");
        config.view.radiusXZ = 1;
        TerrainStream stream(config);
        VoxelWorld world{{0,0,0},{0,0,0}};
        const auto visit = [&](Cell p) {
            stream.Follow(world,Locate(p).chunk);
            FinishGeneration(stream,world);
            // The async path may share a tile across several Y levels. Compare
            // with independently generated chunks including every border cell.
            for (const auto& [c,state] : world.Chunks())
                Check(state.blocks == VoxelChunk::Pack(VoxelTerrain::Generate(c,w)), "Volume changed with load order");
            const auto lo = world.MinCell(), end = world.EndCell();
            for (int x=lo.x; x<end.x; ++x)
                for (int z=lo.z; z<end.z; ++z) {
                    const auto column = VoxelTerrain::Column(x,z,w);
                    int run = 0;
                    for (int y=end.y-1; y>=lo.y; --y) {
                        const auto block = world.GetBlock({x,y,z});
                        if (y >= column.y)
                            Check(block == (y == column.y ? column.top : Type::Air), "Incorrect surface map");
                        if (block != Type::Air) {
                            ++run;
                        } else if (run) {
                            if (y+run+1 < end.y) Check(run >= 3, "Thin rock seam");
                            Check(world.GetBlock({x,y+1,z}) == Type::Stone, "Soil underneath an overhang");
                            run = 0;
                        }
                    }
                }
        };
        visit(Arch);
        for (int z=Arch.z-8; z<=Arch.z+8; ++z)
            for (int y=23; y<=26; ++y)
                Check(!world.IsSolid({Arch.x,y,z}), "Blocked arch span");
        for (int z : {72,88})
            Check(VoxelTerrain::Height(Arch.x,z,w) <= Arch.y, "Arch has no open end");
        for (int x=75; x<=88; ++x)
            Check(world.GetBlock({x,27,Arch.z}) == Type::Stone, "Broken stone arch");
        for (int x : {73,88})
            Check(world.IsSolid({x,Arch.y,Arch.z}), "Missing arch support");

        visit(Entrance);
        const auto mouth = VoxelTerrain::Column(Entrance.x,Entrance.z,w);
        Check(mouth.baseY == 9 && mouth.y == -18 && mouth.top == Type::Stone &&
              VoxelTerrain::Height(Entrance.x,Entrance.z,w) == -17, "Map missed cave floor");
        for (int y=-17; y<=10; ++y)
            Check(!world.IsSolid({Entrance.x,y,Entrance.z}), "Entrance sealed at Y seam");
        for (int x=-31; x<=-13; ++x)
            Check(!world.IsSolid({x,-12,Entrance.z}), "Entrance disconnected from chamber");
        Check(world.GetBlock({Entrance.x,-18,Entrance.z}) == Type::Stone &&
              !world.IsSolid({-14,-11,Entrance.z}) && world.GetBlock({-14,-10,Entrance.z}) == Type::Stone,
              "Underground floor or ceiling material");
        auto sealed = w;
        sealed.entrancePercent = 0;
        Check(VoxelTerrain::Column(Entrance.x,Entrance.z,sealed).y == mouth.baseY, "Entrance probability ignored");

        visit(Tunnel);
        for (int y=-18; y<=-15; ++y)
            for (int x=10; x<=12; ++x)
                for (int z=-14; z<=-12; ++z)
                    Check(!world.IsSolid({x,y,z}), "Tunnel closed at vertical chunk seam");
        // The first wall must have a face pointing into the tunnel, including
        // the floor hit in the chunk below the ray origin.
        const Vector3 eye{float(Tunnel.x),float(Tunnel.y),float(Tunnel.z)};
        for (Cell wall : {Cell{7,-16,-13},{16,-16,-13},{11,-21,-13},{11,-11,-13},{11,-16,-15},{11,-16,-11}}) {
            const auto sign = [](int v) { return (v>0)-(v<0); };
            const int dx=sign(wall.x-Tunnel.x), dy=sign(wall.y-Tunnel.y), dz=sign(wall.z-Tunnel.z);
            const auto hit = Raycast(world,eye,{float(dx),float(dy),float(dz)},{},&w);
            Check(hit && hit->placement && hit->block.x == wall.x && hit->block.y == wall.y &&
                  hit->block.z == wall.z && world.GetBlock(wall) == Type::Stone, "Wrong tunnel wall hit");
            const auto [chunk,local] = Locate(wall);
            const auto neighbors = world.Neighbors(chunk);
            const auto faces = Faces(VoxelMesher::BuildBinaryGreedy(neighbors),neighbors.center);
            const Face face{local.x,local.y,local.z,-dx,-dy,-dz,static_cast<int>(TextureLayer(Type::Stone,-dy))};
            Check(std::count(faces.begin(),faces.end(),face) == 1, "Missing or duplicate interior face");
        }
        auto narrow = config;
        narrow.world.tunnelWidth = 1;
        Check(stream.Edit(world,Tunnel,Type::Ore), "Tunnel edit");
        stream.Open(world,narrow);
        FinishGeneration(stream,world);
        Check(world.GetBlock(Tunnel) == Type::Stone, "Tunnel width or world identity ignored");
        stream.Open(world,config);
        FinishGeneration(stream,world);
        Check(world.GetBlock(Tunnel) == Type::Ore, "Lost edit when returning to tunnel");
        stream.ClearEdits();
        stream.Reload(world);
        FinishGeneration(stream,world);
        Check(!world.IsSolid(Tunnel), "Tunnel edit did not reset");

        // A flat surface with closed entrances has exactly zero density at sea level.
        sealed.amplitude = 0;
        sealed.seaLevel = 0;
        sealed.caveDepth = 64;
        sealed.minY = -19;
        sealed.maxY = 3;
        Check(VoxelTerrain::Height(11,-13,sealed) == 1, "Zero density must be solid");
        const auto filled = VoxelTerrain::Generate({0,-1,-1},sealed);
        sealed.caveDepth = 1;
        const auto carved = VoxelTerrain::Generate({0,-1,-1},sealed);
        Check(std::count(filled.begin(),filled.end(),Type::Air) == 0 &&
              std::count(carved.begin(),carved.end(),Type::Air) > 0, "Cave depth ignored");
        config.world = sealed;
        config.world.entrancePercent = 100;
        config.world.tunnelWidth = 8;
        stream.Open(world,config);
        const Cell floor{11,-19,-13};
        stream.Follow(world,Locate(floor).chunk);
        Check(!stream.Edit(world,floor,Type::Air), "Pending edit pierced bedrock");
        FinishGeneration(stream,world);
        Check(!stream.Edit(world,floor,Type::Air), "Edit pierced bedrock");
        for (int x=-16; x<32; ++x)
            for (int z=-32; z<16; ++z)
                Check(world.GetBlock({x,-19,z}) == Type::Stone && !world.IsSolid({x,-20,z}) &&
                      !world.IsSolid({x,4,z}), "Partial chunk floor or ceiling failed");
        auto single = config.world;
        single.minY = single.seaLevel = single.maxY = -17;
        for (int x : {INT_MIN,INT_MAX}) {
            const auto [c,p] = Locate({x,-17,x});
            const auto blocks = VoxelTerrain::Generate(c,single);
            Check(blocks[(p.x*n+p.y)*n+p.z] == Type::Stone &&
                  std::count(blocks.begin(),blocks.end(),Type::Stone) == n*n, "Single-layer world floor");
        }
    }

    void TestFeatures() {
        auto config = Common::VoxelOptions::Parse("--seed 17").config;
        config.world.generatorVersion = WorldSettings::FeatureVersion;
        const auto w = config.world;
        Check(w.generatorVersion == 4 && w.HasCaves() && !w.HasWater(), "Feature generator");
        auto caves = w;
        caves.generatorVersion = WorldSettings::CaveVersion;
        VoxelWorld region{{-2,-2,-1},{0,1,0}};
        std::vector<ChunkCoord> order;
        for (const auto& pair : region.Chunks()) order.push_back(pair.first);
        VoxelTerrain::Fill(region,w);

        // Verify every cell of an isolated tree, including the eight pieces of
        // its crown. The expected shape is in world coordinates, without clipping.
        for (int dx=-3; dx<=3; ++dx)
            for (int dz=-3; dz<=3; ++dz)
                for (int h=0; h<=7; ++h) {
                    const int r2 = dx*dx+dz*dz;
                    const Cell p{Tree.x+dx,Tree.y+h,Tree.z+dz};
                    const bool leaves = ((h==3 || h==5) && r2<=5) || (h==4 && r2<=10) || (h==6 && r2<=1);
                    const auto ground = VoxelTerrain::Column(p.x,p.z,caves);
                    const auto expected = !r2 && h<=4 ? Type::Wood : leaves ? Type::Leaves :
                                          ground.Material(p.y,caves.minY);
                    Check(region.GetBlock(p) == expected, "Clipped tree, extra trunk or missing leaves");
                }
        Check(region.GetBlock(Crown)==Type::Leaves && region.GetBlock(Shrub)==Type::Leaves &&
              region.GetBlock({2,12,-2})==Type::Leaves && !region.IsSolid({2,13,-2}), "Shrub or crown missing");
        for (int y=-17; y<=-13; ++y)
            Check(region.GetBlock({Vein.x,y,Vein.z})==Type::Ore, "Broken Y seam in vein");

        // Terrain may only gain vegetation in open sky and ore in deep stone.
        // Compare independent, shared-tile and shuffled builds under several seeds.
        std::mt19937 rng{17};
        for (auto seed : {17u,0u,3141592653u}) {
            auto settings = w;
            settings.seed = caves.seed = seed;
            std::map<ChunkCoord,VoxelChunk::Cells> original;
            for (const auto c : order) {
                const auto ground = VoxelTerrain::Generate(c,caves);
                const auto& blocks = original.emplace(c,VoxelTerrain::Generate(c,settings)).first->second;
                const auto base = FirstCell(c);
                const auto tile = VoxelTerrain::Columns(c,settings);
                for (int i=0; i<VoxelChunk::Volume; ++i) {
                    const auto type = blocks[i];
                    if (type == ground[i]) continue;
                    const auto& col = tile.At(i/(n*n),i%n);
                    const int y = base.y+i/n%n;
                    if (type == Type::Ore) {
                        Check(ground[i]==Type::Stone && y>settings.minY && col.y-y>=4, "Ore outside deep rock");
                    } else {
                        Check((type==Type::Wood || type==Type::Leaves) && ground[i]==Type::Air &&
                              y>col.y && y<=settings.maxY, "Vegetation replaced terrain or entered a cave");
                        if (type==Type::Wood)
                            Check(col.y>settings.seaLevel && col.slope<=80 && col.biome!=Biome::Desert &&
                                  (col.top==Type::Grass || col.top==Type::Snow), "Unsuitable tree site");
                    }
                }
            }
            std::map<std::pair<int,int>,std::shared_ptr<const SurfaceTile>> tiles;
            for (int pass=0; pass<2; ++pass) {
                if (!pass) std::reverse(order.begin(),order.end());
                else std::shuffle(order.begin(),order.end(),rng);
                for (const auto c : order)
                    Check(VoxelTerrain::GenerateChunk(c,settings,tiles[{c.x,c.z}]) == original.at(c),
                          "Feature depends on load order or tile reuse");
            }
        }

        config.view.radiusXZ = config.view.radiusY = 1;
        TerrainStream stream(config);
        VoxelWorld world{{0,0,0},{0,0,0}};
        stream.Reload(world);
        const auto visit = [&](ChunkCoord c) {
            stream.Follow(world,c);
            FinishGeneration(stream,world,true);
        };
        const auto tree = Locate(Tree).chunk, ore = Locate(Vein).chunk;
        visit(tree);
        Check(world.GetBlock(Crown)==Type::Leaves && stream.Edit(world,Crown,Type::Air), "Remove remote leaf");
        visit(ore);
        Check(world.GetBlock(Vein)==Type::Ore && stream.Edit(world,Vein,Type::Air), "Mine vein");
        visit({80,1,-70});
        visit(Locate(Crown).chunk);
        Check(!world.IsSolid(Crown) && world.GetBlock(Tree)==Type::Wood &&
              world.GetBlock({-17,16,0})==Type::Leaves, "Crown edit lost or neighboring tree damaged");
        visit(ore);
        Check(!world.IsSolid(Vein) && world.GetBlock({2,-17,8})==Type::Ore, "Vein edit lost after eviction");
        stream.ClearEdits();
        stream.Reload(world);
        FinishGeneration(stream,world);
        Check(world.GetBlock(Vein)==Type::Ore, "Vein missing after reset");
        visit(tree);
        Check(world.GetBlock(Crown)==Type::Leaves, "Crown missing after reset");

        // With identical flat rock and no cavities, changing seed must still
        // change the veins. The floor must survive even in a one-layer world.
        auto flat = w;
        flat.seaLevel = 0;
        flat.amplitude = 0;
        flat.entrancePercent = 0;
        flat.caveDepth = 64;
        const auto rock = VoxelTerrain::Generate(ore,flat);
        ++flat.seed;
        Check(std::count(rock.begin(),rock.end(),Type::Ore)>0 &&
              rock!=VoxelTerrain::Generate(ore,flat), "Vein seed ignored");
        flat.seaLevel = flat.minY = flat.maxY = -7;
        for (int x : {INT_MIN,-1,0,INT_MAX}) {
            const auto c = Locate({x,-7,x}).chunk;
            const auto cells = VoxelTerrain::Generate(c,flat);
            Check(std::count(cells.begin(),cells.end(),Type::Stone)==n*n &&
                  std::count(cells.begin(),cells.end(),Type::Air)==n*n*(n-1), "Features pierced flat bedrock");
            auto shallow = w;
            shallow.minY = -19;
            shallow.amplitude = 5;
            shallow.maxY = 12;
            const auto surface = VoxelTerrain::Generate(Locate({x,0,x}).chunk,shallow);
            for (int i=0; i<VoxelChunk::Volume; ++i)
                if (i/n%n > shallow.maxY)
                    Check(surface[i]==Type::Air, "Feature above partial world ceiling");
        }
    }

    void TestWater() {
        auto config = Common::VoxelOptions::Parse("--seed 17").config;
        const auto w = config.world;
        Check(w.generatorVersion == 5 && w.HasFeatures() && w.HasWater(), "Default water generator");
        // Compare every cell with the dry generator. Reuse the same surface
        // cache across changes of version and across non-aligned sea levels.
        unsigned wet = 0, dry = 0;
        for (int level : {7,0,-1,16}) {
            auto lake = w;
            lake.seaLevel = level;
            auto land = lake;
            land.generatorVersion = WorldSettings::FeatureVersion;
            for (int x : {-4,-3,-2}) for (int z : {1,2}) {
                std::shared_ptr<const SurfaceTile> surface;
                for (int y : {1,0,-1,-2,-3}) {
                    const ChunkCoord c{x,y,z};
                    const auto before = VoxelTerrain::GenerateChunk(c,land,surface);
                    const auto after = VoxelTerrain::GenerateChunk(c,lake,surface);
                    for (int i=0; i<VoxelChunk::Volume; ++i) {
                        const int h = surface->At(i/(n*n),i%n).y;
                        const int wy = y*n+i/n%n;
                        const bool submerged = wy > h && wy <= level;
                        Check(after[i] == (submerged ? Type::Water : before[i]), "Water leaked or missed a column");
                        wet += submerged;
                        dry += wy < h && wy <= level && before[i] == Type::Air;
                    }
                }
            }
        }
        Check(wet && dry, "No lake or covered cave in fixture");
        VoxelWorld region{{-4,-2,1},{-2,1,2}};
        VoxelTerrain::Fill(region,w);
        for (int dx : {-1,0}) for (int dz : {-1,0})
            Check(region.GetBlock({Lake.x+dx,7,Lake.z+dz}) == Type::Water, "Lake seam");
        for (int y = -28; y <= 7; ++y)
            Check(region.GetBlock({Pool.x,y,Pool.z}) == Type::Water, "Deep water seam");
        const Vector3 down{0,-1,0}, eye{-22,12,32};
        const auto top = Raycast(region,eye,down);
        const auto bed = Raycast(region,eye,down,{},&w,WaterPick::Through);
        const auto below = Raycast(region,{-22,2,32},down,{},&w,WaterPick::Through);
        Check(top && top->block.y==7 && top->placement && top->placement->y==8 &&
              bed && bed->block.y==-29 && bed->placement && bed->placement->y==-28 &&
              below && below->block.y==-29, "Water picking or placement failed");
        Check(!Raycast(region,{-22,2,32},{0,1,0},{},&w,WaterPick::Through), "Picked water from below");

        VoxelWorld seam{{0,0,0},{1,0,0}};
        seam.SetBlock({15,1,1},Type::Stone);
        seam.SetBlock({16,1,1},Type::Water);
        const auto check = [&](unsigned left, unsigned right) {
            for (int x : {0,1}) {
                const auto neighbors = seam.Neighbors({x,0,0});
                auto mesh = VoxelMesher::BuildBinaryGreedy(neighbors);
                Check(mesh.Indices32.size()/6 == (x ? right : left) &&
                      Faces(mesh,neighbors.center) == Faces(VoxelMesher::BuildCulling(neighbors),neighbors.center),
                      "Missing shore or internal water wall");
            }
        };
        check(6,5);
        Drain(seam);
        Check(seam.SetBlock({15,1,1},Type::Water) && seam.DirtyCount()==2, "Stone to water missed neighbor");
        check(5,5);
        Drain(seam);
        Check(seam.SetBlock({15,1,1},Type::Leaves) && seam.DirtyCount()==2, "Leaves missed neighbor");
        check(6,5);
        auto mesh = VoxelMesher::BuildBinaryGreedy(seam.Neighbors({1,0,0}));
        const auto ranges = SurfaceRanges::Partition(mesh);
        Check(mesh.Indices32.empty() && ranges.water.size()==5, "Water entered solid draw");
        std::vector<WaterDraw> draws;
        for (float z : {0.f,-16.f,16.f}) for (unsigned word : ranges.water) {
            WaterQuad quad{{16,0,z},word};
            draws.push_back({quad,quad.Center().z});
        }
        SortWater(draws);
        Check(draws.front().depth==17.5f && draws.back().depth==-15.5f, "Water depth sorting");
        for (unsigned i=1;i<draws.size();++i)
            Check(draws[i-1].depth>=draws[i].depth, "Water surfaces out of order");

        config.view.radiusXZ = config.view.radiusY = 1;
        TerrainStream stream(config);
        VoxelWorld world{{0,0,0},{0,0,0}};
        stream.Reload(world);
        const auto visit = [&](ChunkCoord c) {
            stream.Follow(world,c);
            FinishGeneration(stream,world,true);
        };
        visit(Locate(Lake).chunk);
        Check(stream.Edit(world,Lake,Type::Air), "Remove water");
        visit({40,0,-60});
        visit(Locate(Lake).chunk);
        Check(!world.IsSolid(Lake) && world.GetBlock({-49,7,32})==Type::Water, "Generation ran physics early");
        Check(stream.UpdateWater(world,TerrainStream::WaterStep) && world.WaterLevel(Lake)>0,
              "Lake did not refill the hole across the chunk boundary");
        stream.ClearEdits();
        stream.Reload(world);
        FinishGeneration(stream,world);
        Check(world.GetBlock(Lake)==Type::Water, "Lake reset failed");
    }

    void TestWaterFlow() {
        constexpr int full = VoxelWorld::FullWater;
        constexpr double dt = TerrainStream::WaterStep;
        TerrainStream stream;
        VoxelWorld world{{0,0,0},{1,0,0}};
        const Cell left{15,1,8}, right{16,1,8};
        for (int x : {15,16}) {
            world.SetBlock({x,0,8},Type::Stone);
            for (int z : {7,9}) world.SetBlock({x,1,z},Type::Stone);
        }
        for (int x : {14,16,17}) world.SetBlock({x,1,8},Type::Stone);
        Check(stream.Edit(world,{15,4,8},Type::Water),"Cannot pour water");
        Check(!stream.UpdateWater(world,dt/2) && world.WaterLevel({15,4,8})==full,"Early water tick");
        Check(stream.UpdateWater(world,dt/2) && world.WaterLevel({15,3,8})==full &&
              !world.WaterLevel({15,4,8}) && !world.WaterLevel(left),"Gravity skipped a cell");
        Check(stream.UpdateWater(world,dt*2) && world.WaterLevel(left)==full,"Drop missed the floor");
        Check(!stream.UpdateWater(world,dt) && world.GetBlock(right)==Type::Stone,"Dam leaked");
        Check(stream.Edit(world,right,Type::Air),"Opening dam failed");
        Check(!stream.UpdateWater(world,dt,true) && !world.WaterLevel(right),"Invalidated unpublished mesh");
        Check(stream.UpdateWater(world,dt) && world.WaterLevel(left)==full/2 &&
              world.WaterLevel(right)==full/2,"Two cells failed to equalize across seam");
        const auto revision = stream.Revision();
        Check(!stream.UpdateWater(world,dt) && stream.Revision()==revision,"Resting water kept editing terrain");
        const auto above = Raycast(world,{15,1.25f,8},{1,0,0});
        const auto under = Raycast(world,{15,.75f,8},{1,0,0});
        const auto rain = TraceMotion(world,{},{15,2,8},{0,-2,0});
        Check(above && above->block.x==17 && under && under->block.x==15 && rain &&
              rain->type==Type::Water && rain->fraction==.5f,"Partial surface collision");
        Check(stream.Edit(world,{16,0,8},Type::Air),"Cannot drain basin");
        Check(stream.UpdateWater(world,dt) && world.WaterLevel({16,0,8})==full/2,
              "Opening floor did not wake water");
        for (int i=0;i<32;++i) stream.UpdateWater(world,dt);
        int volume=0;
        for (int x=0;x<32;++x) for (int y=0;y<5;++y) for (int z=0;z<16;++z)
            volume += world.WaterLevel({x,y,z});
        Check(volume==full && !world.WaterLevel(left) && !world.WaterLevel(right),"Drain lost water");

        // A merged top, side faces and the neighboring chunk must share vertices.
        VoxelWorld slope{{-1,0,0},{0,0,0}};
        slope.SetBlock({-2,2,3},Type::Water);
        slope.SetBlock({-1,2,3},Type::Water,full/4);
        slope.SetBlock({0,2,3},Type::Water,3*full/4);
        for (int x : {-1,0}) {
            const ChunkCoord c{x,0,0};
            auto mesh = VoxelMesher::BuildBinaryGreedy(slope.Neighbors(c));
            const auto faces = ShapeWater(slope,c,SurfaceRanges::Partition(mesh).water);
            int tops=0;
            for (auto face : faces) {
                if (((face.word>>20)&7)!=3) continue;
                ++tops;
                Check(!(face.word&0xff000) && face.drops!=0,"Merged top not split by changing level");
                if ((face.word&15)==(x ? 15 : 0)) {
                    const unsigned edge = x ? face.drops>>16 : face.drops&65535;
                    Check(edge==0x4040,"Different heights on a shared water edge");
                }
            }
            Check(tops==(x ? 2 : 1),"Missing water top");
        }
        const auto hit = TraceMotion(slope,{},{0,3,3},{0,-2,0});
        Check(hit && std::abs(hit->fraction-.4375f)<.0001f,"Sloped surface height ignored");

        // The fast path must sample the same corners as collisions, including
        // diagonal chunks and a water column in the next vertical layer.
        VoxelWorld seam{{-1,0,-1},{1,1,1}};
        for (int x=-1;x<=16;++x) for (int z=-1;z<=16;++z) {
            seam.SetBlock({x,15,z},Type::Water,1+((x+1)*11+(z+1)*17)%full);
            if ((x+z)%13==0) seam.SetBlock({x,16,z},Type::Water);
        }
        for (int x=0;x<16;++x) for (int z=0;z<16;++z) {
            const unsigned word=x|(z<<4)|(15<<8)|(3<<20);
            const auto faces=ShapeWater(seam,{0,0,0},{word});
            const unsigned expected=seam.WaterDrop({x,15,z}) | (seam.WaterDrop({x,15,z+1})<<8) |
                (seam.WaterDrop({x+1,15,z+1})<<16) | (seam.WaterDrop({x+1,15,z})<<24);
            Check(faces.size()==1 && faces.front().drops==expected,"Surface disagrees with collision height");
        }

        // A closed window edge is not a drain. Continue after a cold load.
        const auto empty = [](ChunkCoord,const WorldSettings&,auto&) { return VoxelChunk::Cells{}; };
        TerrainStream edge({},empty,1);
        VoxelWorld tray{{0,0,0},{0,0,0}};
        for (auto p : {Cell{14,0,8},Cell{15,0,7},Cell{15,0,9}}) edge.Edit(tray,p,Type::Stone);
        edge.Edit(tray,{15,0,8},Type::Water);
        Check(!edge.UpdateWater(tray,dt) && tray.WaterLevel({15,0,8})==full,"Water escaped unloaded edge");
        edge.Move(tray,{0,0,0},{1,0,0});
        Check(!edge.UpdateWater(tray,dt),"Flow entered pending chunk");
        FinishGeneration(edge,tray);
        Check(edge.UpdateWater(tray,dt) && tray.WaterLevel({16,0,8})>0,"Flow did not resume");
        const auto saved = tray.WaterLevel({15,0,8});
        edge.Move(tray,{4,0,0},{4,0,0});
        Check(tray.PartialWater().empty(),"Evicted levels retained");
        edge.Move(tray,{0,0,0},{1,0,0});
        FinishGeneration(edge,tray);
        Check(saved>0 && saved<full && tray.WaterLevel({15,0,8})==saved,"Eviction changed water volume");

        // A submerged passage between two shafts should transmit head even
        // when there is no direct downhill route from the left surface.
        TerrainStream pipe;
        VoxelWorld tube{{0,0,0},{1,0,0}};
        for (int x=13;x<=19;++x) for (int y=0;y<=3;++y) for (int z=7;z<=9;++z) {
            const bool inside=z==8 && (x==14 || x==18 || (!y && x>14 && x<18));
            if (!inside) tube.SetBlock({x,y,z},Type::Stone);
            else if (!y) tube.SetBlock({x,y,z},Type::Water);
        }
        pipe.Edit(tube,{14,1,8},Type::Water);
        Drain(tube);
        for (int i=0;i<32;++i) pipe.UpdateWater(tube,dt);
        Check(tube.WaterLevel({14,1,8})==full/2 && tube.WaterLevel({18,1,8})==full/2 &&
              tube.DirtyCount()==0,"Pressure failed or flow invalidated solid geometry");
        Check(!pipe.UpdateWater(tube,dt),"Equalized pipe did not sleep");
        Check(!tube.SetFlow({13,1,8},full),"Flow replaced a wall");

        // Opening a floor under a two-block column must not leave a gap.
        TerrainStream falling;
        VoxelWorld shaft{{0,0,0},{0,0,0}};
        falling.Edit(shaft,{8,3,8},Type::Water);
        falling.Edit(shaft,{8,4,8},Type::Water);
        falling.UpdateWater(shaft,dt);
        Check(shaft.WaterLevel({8,2,8})==full && shaft.WaterLevel({8,3,8})==full &&
              !shaft.WaterLevel({8,4,8}),"Falling column split apart");

        // Movement at the far edge must not suspend an unrelated local drop.
        TerrainStream moving({},empty,1);
        VoxelWorld local{{0,0,0},{0,0,0}};
        moving.Edit(local,{8,2,8},Type::Water);
        moving.Move(local,{0,0,0},{1,0,0});
        Check(moving.ActivePending() && moving.UpdateWater(local,dt) &&
              local.WaterLevel({8,1,8})==full,"Unrelated generation froze water");

        TerrainStream flat;
        VoxelWorld pool{{0,0,0},{1,0,0}};
        for (int x=9;x<=21;++x) for (int z=2;z<=14;++z)
            if (x==9 || x==21 || z==2 || z==14) pool.SetBlock({x,0,z},Type::Stone);
            else if (x<15) flat.Edit(pool,{x,0,z},Type::Water);
        for (int i=0;i<300;++i) {
            flat.UpdateWater(pool,dt);
            int total=0;
            for (int x=10;x<21;++x) for (int z=3;z<14;++z)
                total+=pool.WaterLevel({x,0,z});
            Check(total==55*full,"Finite reservoir lost volume");
        }
        Check(!flat.UpdateWater(pool,dt),"Flat basin kept oscillating");
    }

    void TestWeather() {
        using Kind = EffectKind;
        using Sky = Precipitation;
        using Vec = DirectX::SimpleMath::Vector3;
        using Options = Common::VoxelOptions;
        const auto config = Options::Parse("--seed 17 --weather rain --no-waterfalls").config;
        Check(config.weather.mode==Sky::Rain && !config.weather.waterfalls &&
              config.world==Options::Parse("--weather auto").config.world, "Weather changed world identity");
        for (auto args : {"--weather rain --benchmark", "--benchmark-large --weather snow", "--stage6"})
            Check(!Options::Parse(args).config.weather.Enabled(), "Weather in reference scene");

        TerrainStream stream(config);
        VoxelWorld world{{0,0,0},{1,1,0}};
        for (int x=0;x<32;++x) for (int z=0;z<16;++z)
            world.SetBlock({x,7,z},x<16 ? Type::Stone : Type::Water);
        const Vec eye{16,10,8};
        const auto run = [](Weather& fx, int ticks, Vec camera) {
            for (int i=0;i<ticks;++i) fx.Update(Weather::Step,camera,{});
        };
        const auto count = [](const Weather& fx, Kind k) {
            return std::count_if(fx.Sprites().begin(),fx.Sprites().end(),
                [&](const WeatherSprite& s){return s.data.kind==float(k);});
        };
        // A newly selected mode should be visible at eye level, even before
        // snow from the top of the emitter could reach the camera.
        Weather sky;
        auto weather = config.weather;
        weather.waterfalls=true;
        sky.Configure(weather);
        sky.Publish(world,stream);
        for (auto mode : {Sky::Rain,Sky::Snow}) {
            weather.mode=mode;
            sky.Configure(weather);
            run(sky,6,eye);
            const auto kind = mode==Sky::Snow ? Kind::Snow : Kind::Rain;
            const auto& sprites=sky.Sprites();
            const auto it=std::find_if(sprites.begin(),sprites.end(),[&](const WeatherSprite& s) {
                return s.data.kind==float(kind) && std::abs(s.center.y-eye.y)<1;
            });
            Check(it!=sprites.end() && !count(sky,kind==Kind::Rain ? Kind::Snow : Kind::Rain),
                  "Missing or stale precipitation on mode switch");
            const auto index=it-sprites.begin();
            const Vec mid=it->center+it->data.along*float(Weather::Step*.5);
            const auto ticks=sky.Ticks();
            sky.Update(Weather::Step*.5,eye,{});
            Check(sky.Ticks()==ticks && (sky.Sprites().at(index).center-mid).Length()<.0001f,
                  "Precipitation did not move between simulation ticks");
            sky.Update(Weather::Step*.5,eye,{});
            Check(sky.Ticks()==ticks+1,"Two half steps must advance exactly one weather tick");
        }
        weather.mode=Sky::Clear;
        sky.Configure(weather);
        run(sky,1,eye);
        Check(sky.Overcast()==0 && sky.Sprites().empty(),"Clear sky retained precipitation");

        // Surface snow is separate from the material, including permanent
        // snow blocks. Only the uppermost dry surface collects a layer.
        {
            VoxelWorld yard{{0,0,0},{1,1,0}};
            yard.SetBlock({15,7,8},Type::Grass);
            yard.SetBlock({15,12,8},Type::Wood);
            yard.SetBlock({16,7,8},Type::Snow);
            yard.SetBlock({17,7,8},Type::Water);
            Weather powder;
            auto storm = config.weather;
            storm.mode=Sky::Snow;
            storm.intensity=100;
            powder.Configure(storm);
            powder.Publish(yard,stream);
            run(powder,60,eye);
            const auto& layer=powder.SnowCover();
            Check(layer.size()==2 && layer[0].base==Vec{15,12.5f,8} &&
                  layer[1].base==Vec{16,7.5f,8},"Snow below roof, over water or in air");
            const auto first=layer[0].depth;
            run(powder,60,eye);
            Check(layer.size()==2 && first>0 && layer[0].depth>first,"Snow did not accumulate");
            run(powder,510,eye);
            Check(layer.size()==2 && layer[0].depth==Weather::MaxSnowDepth,"Unbounded snow");

            storm.mode=Sky::Clear;
            powder.Configure(storm);
            powder.Publish(yard,stream);
            run(powder,30,eye);
            Check(layer.size()==2 && layer[0].depth==Weather::MaxSnowDepth,"Clear skies lost snow");
            yard.SetBlock({15,12,8},Type::Air);
            powder.Publish(yard,stream,{{15,12,8}});
            powder.Update(0,eye-Vec{16,0,0},{16,0,0});
            Check(layer.size()==1 && layer[0].base==Vec{0,7.5f,8},"Floating or transferred snow after edit");

            // A new chunk has seen the same storm. Keep the exposed grass
            // clean when an overlapping chunk changes its local coordinates.
            yard.Resize({-1,0,0},{1,1,0});
            yard.SetBlock({-1,8,8},Type::Stone);
            powder.Publish(yard,stream,{},true);
            powder.Update(0,eye,{});
            Check(layer.size()==2 && layer[0].base==Vec{-1,8.5f,8} &&
                  layer[0].depth==Weather::MaxSnowDepth && layer[1].base==Vec{16,7.5f,8},
                  "Snow changed across a streaming boundary");
            yard.Resize({0,0,0},{1,1,0});
            powder.Publish(yard,stream,{},true);

            storm.mode=Sky::Rain;
            storm.intensity=0;
            powder.Configure(storm);
            run(powder,30,eye);
            Check(layer.size()==1 && layer[0].depth==Weather::MaxSnowDepth,"Dry weather melted snow");
            storm.intensity=100;
            powder.Configure(storm);
            powder.Publish(yard,stream);
            run(powder,90,eye);
            Check(layer.size()==1 && layer[0].depth>0 && layer[0].depth<Weather::MaxSnowDepth,
                  "Rain must melt snow gradually");
            run(powder,240,eye);
            Check(layer.empty() && yard.GetBlock({16,7,8})==Type::Snow &&
                  yard.GetBlock({15,7,8})==Type::Grass && yard.GetBlock({17,7,8})==Type::Water,
                  "Rain changed base blocks or left residual snow");
        }

        // Travel faster than a flake can fall through the original volume.
        VoxelWorld corridor{{0,0,0},{7,1,2}};
        weather.mode=Sky::Snow;
        weather.windSpeed=0;
        weather.waterfalls=false;
        Weather flight;
        flight.Configure(weather);
        flight.Publish(corridor,stream);
        for (int i=0;i<120;++i) run(flight,1,{24+i*.5f,12,24});
        Check(std::any_of(flight.Sprites().begin(),flight.Sprites().end(),[](const WeatherSprite& s) {
            return s.data.kind==float(Kind::Snow) && s.center.x>84 && std::abs(s.center.y-12)<1;
        }),"Camera outran the snow");

        Weather rain, twin;
        auto settings = config.weather;
        settings.windSpeed = 0;
        for (auto fx : {&rain,&twin}) {
            fx->Configure(settings);
            fx->Publish(world,stream);
        }
        run(rain,120,eye);
        for (int i=0;i<60;++i) twin.Update(2*Weather::Step,eye,{});
        Check(count(rain,Kind::Rain)>0 && count(rain,Kind::Ring)>0 && count(rain,Kind::Spray)>0,
              "Rain needs water ripples and ground splashes");
        Check(rain.Ticks()==120 && twin.Ticks()==120 && rain.Sprites().size()==twin.Sprites().size(),
              "Weather depends on frame duration");
        twin.Update(0,eye-Vec{16,0,0},{16,0,0});
        for (size_t i=0;i<rain.Sprites().size();++i) {
            const auto& a=rain.Sprites()[i];
            const auto& b=twin.Sprites()[i];
            Check(a.center-Vec{16,0,0}==b.center && a.data.kind==b.data.kind && a.data.along==b.data.along,
                  "Particle changed world position on rebase");
        }

        // Add a one-block roof across x=16 while rain is already falling.
        const auto roof = [&](Type type) {
            for (int x=0;x<32;++x) for (int z=0;z<16;++z) world.SetBlock({x,12,z},type);
        };
        roof(Type::Leaves);
        const auto hit = TraceMotion(world,{}, {15,20,8},{0,-14,0});
        Check(hit && hit->type==Type::Leaves && std::abs(hit->fraction-7.5f/14)<1.e-6f,
              "Swept motion missed first cell");
        Check(TraceMotion(world,{16,0,0},{0,13,8},{0,-.5f,0}).has_value() &&
              !TraceMotion(world,{16,0,0},{0,13,8},{0,-.49f,0}),"Wrong segment end");
        for (auto mode : {Sky::Rain,Sky::Snow}) {
            settings.mode=mode;
            rain.Configure(settings);
            rain.Publish(world,stream);
            run(rain,300,eye);
            Check(count(rain,mode==Sky::Rain ? Kind::Rain : Kind::Snow)>0, "Empty sky");
            for (const auto& s : rain.Sprites()) Check(s.center.y>=12.5f,"Precipitation under roof");
        }
        Check(count(rain,Kind::Melt)>0 && world.GetBlock({16,12,8})==Type::Leaves, "Snow changed foliage");
        roof(Type::Air);
        world.SetLoading({0,1,0},true);
        rain.Publish(world,stream);
        run(rain,360,eye);
        bool below = false;
        for (const auto& s : rain.Sprites()) {
            Check(s.center.x>=15.5f,"Precipitation in pending column");
            below |= s.center.y<12.5f;
        }
        Check(below,"Removed roof still blocked snow");
        world.SetLoading({0,1,0},false);
        settings.intensity=0;
        rain.Configure(settings);
        Check(rain.Sprites().empty() && !rain.ParticleCount(),"Zero intensity left particles");

        // A raised pool at the chunk corner spills east through the Y seam.
        world.SetBlock({15,23,8},Type::Water);
        for (auto block : {Cell{14,23,8},Cell{15,23,7},Cell{15,23,9}})
            world.SetBlock(block,Type::Stone);
        Weather fall;
        WeatherSettings springs;
        springs.waterfalls=true;
        fall.Configure(springs);
        fall.Publish(world,stream);
        run(fall,3,eye);
        Check(fall.Falls().size()==1 && fall.Falls()[0].Drop()==16 &&
              fall.Falls()[0].impact.x==16 && world.WaterLevel({16,23,8})==28 &&
              count(fall,Kind::Foam)==1 && count(fall,Kind::Ring)==1, "Missing waterfall or foam");
        const auto tall = count(fall,Kind::Spray);
        for (int y=8;y<23;++y)
            Check(world.WaterLevel({16,y,8})==VoxelWorld::FullWater && !world.WaterLevel({17,y,8}),
                  "Waterfall skipped a cell or spread in mid-air");
        const auto picked=Raycast(world,{18,15,8},{-1,0,0});
        Check(picked && picked->block==Cell{16,15,8},"Waterfall missing from voxel picking");
        VoxelChunk scratch;
        const auto wet=world.MeshNeighbors({1,1,0},scratch,true);
        const auto sparse=VoxelMesher::BuildWater(world,{1,1,0});
        Check(sparse==VoxelMesher::BuildWater(wet),"Sparse waterfall faces differ at a chunk seam");
        const auto sheet=ShapeWater(world,{1,1,0},sparse);
        int sides=0;
        for (auto face : sheet) {
            if (((face.word>>20)&7)!=4) continue;
            const int y=(face.word>>4)&15, h=1+((face.word>>16)&15);
            Check((y==0 && h==7 && !face.drops) || (y==7 && h==1 && face.drops),
                  "A sloped lip split the flat side or lost its corner heights");
            ++sides;
        }
        Check(sides==2,"Expected a merged vertical side and one shaped lip");
        Check(wet.GetBlock(0,-1,8)==Type::Water && wet.GetBlock(-1,7,8)==Type::Water &&
              !sheet.empty(),
              "Waterfall missing at chunk seam");
        const auto beforeHitch=fall.Ticks();
        fall.Update(.402,eye,{});
        Check(fall.Ticks()-beforeHitch==2 && world.WaterLevel({16,8,8}) && count(fall,Kind::Spray)>0,
              "Weather hitch caused runaway catch-up or lost the waterfall");
        fall.Update(0,eye,{});
        Check(fall.Ticks()==beforeHitch+2,"Weather carried a hitch into later frames");
        const Cell spring{15,23,8}, landing{16,8,8};
        world.SetBlock(landing,Type::Water,VoxelWorld::FullWater/2);
        fall.Publish(world,stream,{landing});
        Check(fall.Falls().size()==1 && fall.Falls().front().impact.y==8,
              "Changing water did not update a neighboring waterfall");
        world.SetBlock(spring,Type::Air);
        fall.Publish(world,stream,{spring});
        // A neighboring stone ledge may become the natural spring for this chunk.
        Weather rebuilt;
        rebuilt.Configure(springs);
        rebuilt.Publish(world,stream);
        Check(fall.Falls().size()==rebuilt.Falls().size(),"Waterfall count differs from full rebuild");
        for (size_t i=0;i<fall.Falls().size();++i) {
            const auto& a=fall.Falls()[i].source;
            const auto& b=rebuilt.Falls()[i].source;
            Check((a.x!=spring.x || a.y!=spring.y || a.z!=spring.z) &&
                  a.x==b.x && a.y==b.y && a.z==b.z,"Drained source still emits a waterfall");
        }
        world.SetBlock(spring,Type::Water);
        world.SetBlock(landing,Type::Air);
        fall.Publish(world,stream,{spring,landing});
        Check(fall.Falls().size()==1 && fall.Falls().front().impact.y==7,"Stale falling water column");
        // A log forces the water sideways. The neighboring cells must fill
        // before the cascade resumes, including below the chunk seam.
        world.SetBlock({16,19,8},Type::Wood);
        std::vector<Cell> changed;
        fall.Publish(world,stream,{{16,19,8}},false,&changed);
        run(fall,60,eye);
        Check(fall.Falls().size()==1 && fall.Falls()[0].Drop()==4 &&
              count(fall,Kind::Foam)>0 && count(fall,Kind::Spray)>0, "Missing splash below bend");
        Check(world.GetBlock({16,19,8})==Type::Wood && !world.WaterLevel({16,18,8}) &&
              world.WaterLevel({16,20,8})==32 && world.WaterLevel({17,20,8})==28 &&
              world.WaterLevel({17,19,8})==32 && world.WaterLevel({17,8,8})==32 &&
              std::find(changed.begin(),changed.end(),Cell{17,8,8})!=changed.end(),
              "Bend cut through the log or stopped above the pool");
        const auto bent=world.Waterfalls();
        fall.Reset();
        fall.Publish(world,stream);
        Check(world.Waterfalls()==bent,"Incremental and rebuilt bends differ");
        // A closed rim must stop the flow and all lower splashes.
        const std::vector<Cell> rim{{15,20,8},{17,20,8},{16,20,7},{16,20,9}};
        for (auto p : rim) world.SetBlock(p,Type::Wood);
        fall.Publish(world,stream,rim);
        run(fall,3,eye);
        for (const auto& s : fall.Sprites()) Check(s.center.y>=19.5f,"Splash below closed rim");
        Check(count(fall,Kind::Spray)>0 && count(fall,Kind::Spray)<tall &&
              !count(fall,Kind::Foam) && !world.WaterLevel({17,19,8}),
              "Shorter enclosed fall retained a downstream cascade");
        for (auto p : rim) world.SetBlock(p,Type::Air);
        fall.Publish(world,stream,rim);
        Check(world.Waterfalls()==bent,"Opening a rim did not restart the cascade");
        world.SetBlock({16,19,8},Type::Air);
        fall.Publish(world,stream,{{16,19,8}});
        Check(!world.WaterLevel({17,19,8}) && world.WaterLevel({16,19,8})==32,
              "Water remained suspended after removing the ledge");
        fall.Configure({});
        fall.Publish(world,stream);
        Check(fall.Sprites().empty() && fall.Falls().empty() && !fall.ParticleCount() &&
              world.Waterfalls().empty() && world.GetBlock(spring)==Type::Water &&
              world.GetBlock({16,7,8})==Type::Water,"Disabling springs damaged the pool or left water");

        // A straight trough followed by a 90 degree turn, then a second drop.
        {
            VoxelWorld channel{{0,0,0},{1,1,0}};
            Weather cascade;
            cascade.Configure(springs);
            channel.SetBlock(spring,Type::Water);
            for (auto p : {Cell{14,23,8},Cell{15,23,7},Cell{15,23,9},Cell{15,15,8}})
                channel.SetBlock(p,Type::Wood);
            for (int x=16;x<=25;++x) {
                channel.SetBlock({x,14,8},Type::Wood);
                for (int z : {7,9}) channel.SetBlock({x,15,z},Type::Wood);
            }
            channel.SetBlock({19,7,9},Type::Water);
            cascade.Publish(channel,stream);
            for (int i=0;i<=8;++i)
                Check(channel.WaterLevel({16+i,15,8})==VoxelWorld::FullWater*(8-i)/8,
                      "Incorrect horizontal reach or depth on shelf");
            Check(channel.WaterDrop({17,15,8})==0 && channel.WaterDrop({18,15,8})==24,
                  "Gap at the foot of the falling column");
            const auto shelf=ShapeWater(channel,{1,0,0},VoxelMesher::BuildWater(channel.Neighbors({1,0,0},true)));
            Check(std::any_of(shelf.begin(),shelf.end(),[](WaterFace face) {
                return ((face.word>>20)&7)==3 && (face.word&0xfff)==0xf81 && face.drops==0x18180000;
            }),"Rendered bend does not meet the vertical column");
            channel.SetBlock({19,15,9},Type::Air);
            cascade.Publish(channel,stream,{{19,15,9}});
            Check(!channel.WaterLevel({20,15,8}) && channel.WaterLevel({19,15,9})==16 &&
                  channel.WaterLevel({19,14,9})==32 && channel.WaterLevel({19,8,9})==32 &&
                  !channel.WaterLevel({18,14,9}),"Water cut a corner or missed the lower pool");
            const Cell plug{19,12,9};
            Check(stream.Edit(channel,plug,Type::Wood),"Cannot block a derived water cell");
            cascade.Publish(channel,stream,{plug});
            Check(channel.GetBlock(plug)==Type::Wood && !channel.WaterLevel({19,11,9}) &&
                  stream.Edit(channel,plug,Type::Air) && stream.Edits().empty(),
                  "Waterfall persisted as a terrain edit");
            cascade.Publish(channel,stream,{plug});
            Check(channel.WaterLevel(plug)==32 && channel.WaterLevel({19,11,9})==32,
                  "Cascade did not refill after removing the dam");
        }

        // Two independent springs feed the same column. Removing one must
        // restore the other's fractional lip without draining the shared run.
        {
            VoxelWorld joined{{0,0,0},{1,1,0}};
            Weather flow;
            flow.Configure(springs);
            const Cell right{17,21,8};
            for (Cell s : {spring,right}) {
                joined.SetBlock(s,Type::Water);
                for (int dz : {-1,1}) joined.SetBlock({s.x,s.y,s.z+dz},Type::Wood);
                joined.SetBlock({s.x+(s.x<16 ? -1 : 1),s.y,s.z},Type::Wood);
            }
            joined.SetBlock({16,7,8},Type::Water);
            flow.Publish(joined,stream);
            Check(flow.Falls().size()==2 && joined.WaterLevel({16,21,8})==32,"Unmerged springs");
            joined.SetBlock(spring,Type::Air);
            std::vector<Cell> dirty;
            flow.Publish(joined,stream,{spring},false,&dirty);
            Check(dirty.size()==3 && joined.WaterLevel({16,21,8})==28 &&
                  joined.WaterLevel({16,20,8})==32 && !joined.WaterLevel({16,22,8}),
                  "Removing one spring damaged a shared cascade or republished unchanged cells");
            const auto c=ChunkCoord{1,1,0};
            Check(VoxelMesher::BuildWater(joined,c)==VoxelMesher::BuildWater(joined.Neighbors(c,true)),
                  "Sparse path omitted water in a mixed chunk");
            joined.SetBlock(right,Type::Air);
            flow.Publish(joined,stream,{right});
            Check(joined.Waterfalls().empty(),"Last spring left cached water");
        }
        // A probe beyond the window is a dependency even while the exit is closed.
        {
            VoxelWorld edge{{0,0,0},{0,1,0}};
            Weather flow;
            flow.Configure(springs);
            edge.SetBlock({14,23,8},Type::Water);
            for (Cell p : {Cell{13,23,8},Cell{14,23,7},Cell{14,23,9},Cell{15,14,8},
                           Cell{14,15,8},Cell{15,15,7},Cell{15,15,9}})
                edge.SetBlock(p,Type::Wood);
            flow.Publish(edge,stream);
            const auto closed=edge.Waterfalls();
            edge.Resize({0,0,0},{1,1,0});
            edge.SetBlock({16,7,8},Type::Water);
            flow.Publish(edge,stream);
            Check(edge.WaterLevel({16,15,8})==28 && edge.WaterLevel({16,8,8})==32,
                  "Newly loaded exit did not invalidate a cached waterfall");
            edge.Resize({0,0,0},{0,1,0});
            flow.Publish(edge,stream);
            Check(edge.Waterfalls()==closed,"Unloaded exit left a stale flow");
        }

        stream.Reload(world);
        const auto visit = [&](ChunkCoord c) {
            stream.Follow(world,c);
            FinishGeneration(stream,world,true);
            fall.Publish(world,stream);
        };
        const auto checkSource = [&](int y) {
            int found=0;
            for (const auto& f : fall.Falls())
                if (f.source.x==22 && f.source.y==24 && f.source.z==29) {
                    ++found;
                    Check(f.impact.x==21 && f.impact.z==29 && f.impact.y==y, "Spring changed position");
                }
            Check(found==1,"Missing or duplicate spring");
        };
        springs.mode=Sky::Auto;
        fall.Configure(springs);
        visit({0,1,1});
        checkSource(7);
        const auto checkRoutes=[&] {
            VoxelWorld copy(world,world.Bounds());
            Weather fresh;
            fresh.Configure(springs);
            fresh.Publish(copy,stream);
            Check(world.Waterfalls()==copy.Waterfalls(),"Cached cascades differ from a fresh snapshot");
        };
        const Cell obstruction{21,16,29};
        Check(stream.Edit(world,obstruction,Type::Stone),"Cannot obstruct natural spring");
        fall.Publish(world,stream,{obstruction});
        checkRoutes();
        checkSource(16);
        visit({1,1,1});
        checkRoutes();
        Check(stream.Edit(world,obstruction,Type::Air),"Cannot restore natural spring");
        fall.Publish(world,stream,{obstruction});
        checkRoutes();
        visit({0,1,1});
        checkRoutes();
        visit({40,1,-20});
        visit({0,1,1});
        checkSource(7);
        run(fall,60,{16,15,12});
        Check(fall.SnowFraction()==0 && count(fall,Kind::Rain)>0, "Expected rain in plains");
        run(fall,1,{32,25,24});
        Check(fall.SnowFraction()>0 && fall.SnowFraction()<.1f,"Abrupt climate transition");
        run(fall,180,{32,25,24});
        Check(fall.SnowFraction()>.95f && count(fall,Kind::Snow)>0, "Expected mountain snow");

        // A high, windless storm keeps enough drops airborne to fill the pool.
        springs.mode=Sky::Rain;
        springs.windSpeed=0;
        springs.intensity=100;
        fall.Configure(springs);
        run(fall,180,{16,60,12});
        Check(fall.ParticleCount()==Weather::MaxParticles,"Particle limit ineffective");
        springs.waterfalls=false;
        fall.Configure(springs);
        visit({-3,0,2});
        run(fall,90,{-48,11,32});
        bool ripples=false;
        for (const auto& s : fall.Sprites())
            if (s.data.kind==float(Kind::Ring) && std::abs(s.center.x+48)<3 && std::abs(s.center.z-32)<3)
                ripples=true;
        Check(ripples && world.GetBlock({-48,7,32})==Type::Water, "No rain on reference lake");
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
            const auto blocked = stream.Pump(world,true);
            Check(blocked.paused && !blocked.started && !stream.InFlight(), "Upload pressure did not pause pending work");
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
            Check(!stream.Pump(world,true).paused, "Empty generation queue reported as paused");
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
                auto solid = VoxelMesher::BuildBinaryGreedy(neighbors);
            auto water = SurfaceRanges::Partition(solid).water;
            auto dynamic = VoxelMesher::BuildWater(neighbors);
            std::sort(water.begin(),water.end());
            std::sort(dynamic.begin(),dynamic.end());
            Check(water==dynamic,"Dynamic and static water surfaces differ");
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
        else if (suite == "Camera") TestCamera();
        else if (suite == "Streaming") TestStreaming();
        else if (suite == "Streaming3D") TestStreaming3D();
        else if (suite == "Settings") TestSettings();
        else if (suite == "Scheduler") TestScheduler();
        else if (suite == "Generation") TestGeneration();
        else if (suite == "Biomes") TestBiomes();
        else if (suite == "Caves") TestCaves();
        else if (suite == "Features") TestFeatures();
        else if (suite == "Water") TestWater();
        else if (suite == "WaterFlow") TestWaterFlow();
        else if (suite == "Weather") TestWeather();
        else if (suite == "Lod") TestLod();
        else if (suite == "Saves") TestSaves();
        else if (suite == "MeshBenchmark") { MeshBenchmark(); return 0; }
        else if (suite == "Benchmark") Benchmark();
        else throw std::runtime_error("Unknown VoxelTests suite");
        std::cout << suite << " OK\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
