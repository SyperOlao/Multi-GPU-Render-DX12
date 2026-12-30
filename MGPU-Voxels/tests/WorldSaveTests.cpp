#include "Surface.h"
#include "App/VoxelOptions.h"
#include "Voxels/WorldSave.h"
#include <fstream>
#include <thread>

namespace VoxelTest {
    namespace fs = std::filesystem;
    namespace {
        struct TestFolder {
            fs::path root=fs::temp_directory_path()/("MGPU-VoxelSaves-"+std::to_string(WorldSave::Clock::now().time_since_epoch().count()));
            TestFolder() { Check(fs::create_directory(root),"Cannot create isolated test world"); }
            ~TestFolder() { std::error_code ec; fs::remove_all(root,ec); }
        };

        std::string ReadFileBytes(const fs::path& file) {
            std::ifstream in(file,std::ios::binary);
            Check(bool(in),"Missing world file");
            return {std::istreambuf_iterator<char>(in),{}};
        }

        void WriteFileBytes(const fs::path& file,const std::string& data) {
            std::ofstream out(file,std::ios::binary);
            Check(bool(out.write(data.data(),data.size())),"Cannot prepare damaged save");
        }

        template<class F>
        void Reject(F test) {
            try { test(); }
            catch (const std::exception&) { return; }
            throw std::runtime_error("Invalid save or command line accepted");
        }
    }

    void TestSaves() {
        using Type=BlockType;
        using Options=Common::VoxelOptions;
        using Clock=WorldSave::Clock;
        TestFolder dir;
        const auto& root=dir.root;
        Reject([]{ Options::Parse("--slot 0"); });
        Reject([]{ Options::Parse("--slot 1000000"); });
        Reject([]{ Options::Parse("--slot 2 --benchmark"); });
        Reject([&]{ WorldSave invalid(root,Options::Parse("--stage6").config,false); });
        auto cfg=Options::Parse("--slot 31 --seed 17 --weather snow").config;
        cfg.view.radiusXZ=1;
        cfg.view.radiusY=2;
        cfg.weather.windSpeed=9;
        cfg.weather.windAngle=315;
        cfg.weather.intensity=55;
        const auto id=WorldSave::Id(cfg);
        const auto file=root/id/"world.vxl";
        const auto temp=root/id/"world.vxl.tmp";
        const SavedCamera camera{{-160000000,16,48000000},{.125f,-7.75f,9.5f},{-16,123,0},true};
        auto twin=cfg;
        ++twin.slot;
        Check(WorldSave::Id(twin)!=id && twin.world==cfg.world,"World slot changed generator");
        const auto center=Locate(Lake).chunk;
        const Cell high{-48,32,32}, low{-49,-16,32}, restored{-47,7,32};
        const auto wait=[&](WorldSave& save,TerrainStream& stream) {
            const auto deadline=Clock::now()+std::chrono::seconds(10);
            while (save.Busy()) {
                Check(Clock::now()<deadline,"Save timeout");
                save.Update(stream,camera,{});
                std::this_thread::yield();
            }
            Check(save.Error().empty(),save.Error().c_str());
        };

        {
            VoxelWorld world{{0,0,0},{0,0,0}};
            TerrainStream stream(cfg);
            stream.Reload(world);
            stream.Follow(world,center);
            FinishGeneration(stream,world,true);
            WorldSave save(root,cfg,true);
            Check(!save.Camera() && world.GetBlock(Lake)==Type::Water,"Incorrect fresh world");
            const auto base=world.GetBlock(restored);
            Check(stream.Edit(world,restored,Type::Snow) && stream.Edit(world,restored,base) &&
                  stream.Edits().empty(),"Restoring terrain left a delta");
            Check(stream.Edit(world,Lake,Type::Air),"Cannot remove lake block");
            save.Update(stream,camera,{},false,Clock::now()+WorldSave::Interval);
            Check(save.Busy(),"Autosave did not start");
            // Mutate after handoff but before collecting the first completion.
            Check(stream.Edit(world,high,Type::Wood),"Cannot place high block");
            wait(save,stream);
            Check(save.Dirty(),"Older completion acknowledged newer edit");
            WorldSave first(root,cfg,false);
            Check(first.TakeEdits().size()==1,"Snapshot changed after submission");
            Check(stream.Edit(world,low,Type::Leaves),"Cannot place low block");
            stream.Follow(world,{50,0,-60});
            save.Update(stream,camera,{});
            Check(save.Busy(),"Eviction did not schedule dirty snapshot");
            wait(save,stream);
            Check(!save.Dirty(),"Current revision still dirty");
            FinishGeneration(stream,world,true);
            Check(!world.Bounds().Contains(center),"Lake was not evicted");

            // The writer must also handle edits to unloaded placeholders.
            stream.Follow(world,center);
            Check(stream.Edit(world,high,Type::Air),"Cannot undo placement while pending");
            Check(stream.Edit(world,high,Type::Wood),"Cannot reapply while pending");
            const Cell air{-46,32,32};
            Check(stream.Edit(world,air,Type::Air),"Cannot edit pending placeholder");
            Check(save.Flush(stream,camera,{}),"Cold snapshot failed");
            FinishGeneration(stream,world,true);
            Check(stream.Edits().size()==3,"Pending no-op was not pruned");
        }
        {
            // A partial temp never wins over a verified published file.
            WriteFileBytes(temp,"interrupted");
            WorldSave reopened(root,Options::Parse("").config,true);
            const auto& settings=reopened.Config();
            Check(settings.SaveKey()==cfg.SaveKey() && settings.view.radiusXZ==1 &&
                  settings.weather.mode==Precipitation::Snow && settings.weather.windSpeed==9 &&
                  settings.weather.windAngle==315 && settings.weather.intensity==55 &&
                  reopened.Camera()==camera,"World metadata or rebased camera changed");
            auto edits=reopened.TakeEdits();
            Check(edits.size()==3 && edits.at(Locate(high).chunk).size()==1,"Redundant save records");
            TerrainStream stream(settings);
            stream.RestoreEdits(settings,std::move(edits));
            VoxelWorld world{{0,0,0},{0,0,0}};
            stream.Reload(world);
            stream.Follow(world,center);
            FinishGeneration(stream,world,true);
            Check(world.GetBlock(Lake)==Type::Air && world.GetBlock(high)==Type::Wood &&
                  world.GetBlock(low)==Type::Leaves,"Blocks changed after restart");
            Check(stream.Edit(world,Lake,Type::Water) && !stream.Edits().count(center),
                  "Failed to drop restored deletion after reloading");
            const auto original=ReadFileBytes(file);
            fs::remove(temp);
            fs::create_directory(temp); // deny creation of the temporary file
            Check(!reopened.Flush(stream,camera,{}) && reopened.Dirty() && !reopened.Error().empty() &&
                  ReadFileBytes(file)==original && world.GetBlock(Lake)==Type::Water,"Failed save lost data");
            fs::remove(temp);
            Check(reopened.Flush(stream,camera,{}) && !reopened.Dirty(),"Retry failed");
            WorldSave stale(root,cfg,false);
            stream.ClearEdits();
            Check(reopened.Flush(stream,camera,{}),"Reset was not saved");
            Check(!stale.Flush(stream,camera,{}),"A stale writer replaced a newer file");
            WorldSave empty(root,cfg,false);
            Check(empty.TakeEdits().empty(),"Reset left disk edits");
        }
        {
            WorldSave second(root,twin,false);
            TerrainStream stream(twin);
            VoxelWorld world{center,center};
            stream.Reload(world);
            FinishGeneration(stream,world);
            Check(world.GetBlock(Lake)==Type::Water && stream.Edit(world,Lake,Type::Ore),"Slot isolation");
            Check(second.Flush(stream,camera,{}),"Second slot save failed");
            auto resized=twin;
            resized.view.radiusXZ=128;
            resized.view.radiusY=4;
            resized.view.lod=2;
            stream.UpdateView(resized);
            Check(second.Flush(stream,camera,{}),"Distance-only change was not saved");
            WorldSave recent(root,cfg,true), original(root,cfg,false);
            Check(recent.Config().view.SameRadii(resized.view) && recent.Config().view.lod==2 && recent.Camera()==camera &&
                  original.Config().view.SameRadii(cfg.view),"Distance did not persist per world");
            Check(recent.Config().slot==twin.slot && recent.TakeEdits().size()==1 &&
                  original.TakeEdits().empty(),"Cross-slot leak");
        }
        {
            auto liquid=cfg;
            liquid.slot=33;
            TerrainStream stream(liquid);
            const ChunkCoord first{center.x-1,center.y,center.z-1};
            VoxelWorld world{first,center};
            stream.Reload(world);
            FinishGeneration(stream,world);
            Check(stream.Edit(world,Lake,Type::Air) && stream.UpdateWater(world,TerrainStream::WaterStep),
                  "No lake flow for save test");
            const int level=world.WaterLevel(Lake);
            Check(level>0 && level<VoxelWorld::FullWater,"Expected partial water on generated water");
            WorldSave writer(root,liquid,false);
            Check(writer.Flush(stream,camera,{}),"Failed to save partial water");
            const auto path=root/WorldSave::Id(liquid)/"world.vxl";
            Check(ReadFileBytes(path)[4]==2,"Missing water format version");
            WorldSave reader(root,liquid,false);
            TerrainStream restored(liquid);
            restored.RestoreEdits(liquid,reader.TakeEdits());
            VoxelWorld loaded{first,center};
            restored.Reload(loaded);
            FinishGeneration(restored,loaded);
            Check(loaded.PartialWater()==world.PartialWater() && loaded.WaterLevel(Lake)==level,
                  "Restart lost water levels matching the base material");
            Check(reader.TakeSnow().depth==0 && reader.Flush(restored,camera,{.125f}),
                  "Cannot upgrade a world with water");
            WorldSave mixed(root,liquid,false);
            const auto lakeLevel=mixed.TakeEdits().at(center).at(CellIndex(Locate(Lake).local)).waterLevel;
            Check(mixed.TakeSnow().depth==.125f && lakeLevel==level,
                  "Snow replaced fractional water");
        }
        {
            auto snowy=cfg;
            snowy.slot=34;
            snowy.weather.intensity=100;
            const auto path=root/WorldSave::Id(snowy)/"world.vxl";
            TerrainStream stream(snowy);
            VoxelWorld yard{{-1,0,0},{0,1,0}};
            stream.Reload(yard);
            FinishGeneration(stream,yard);
            Weather sky;
            sky.Configure(snowy.weather);
            for (int x=-2;x<=0;++x)
                Check(stream.Edit(yard,{x,28,8},Type::Stone),"Cannot build snowy roof");
            sky.Publish(yard,stream);
            const auto run=[](Weather& fx,int ticks) {
                for (int i=0;i<ticks;++i) fx.Update(Weather::Step,{0,30,8},{});
            };
            const auto roof=[](const Weather& fx,int x) {
                for (const auto& cap : fx.SnowCover())
                    if (cap.base.x==x && cap.base.z==8) return cap.depth;
                return 0.f;
            };
            run(sky,180);
            for (int x : {-1,0}) {
                const Cell p{x,29,8};
                Check(stream.Edit(yard,p,Type::Wood),"Cannot extend snowy roof");
                sky.Publish(yard,stream,{p});
                if (x==-1) run(sky,60);
            }
            sky.Update(0,{0,30,8},{});
            const auto thick=roof(sky,-2), thin=roof(sky,-1);
            Check(thick>thin && thin>0 && !roof(sky,0),"Missing local snowfall differences");
            const auto before=sky.Snow().local;
            snowy.weather.mode=Precipitation::Clear;
            sky.Configure(snowy.weather);
            stream.UpdateView(snowy);
            sky.Suspend(); // Diagnostic scenes hide the world without discarding it.
            WorldSave writer(root,snowy,false);
            Check(writer.Flush(stream,camera,sky.Snow()) && ReadFileBytes(path)[4]==3,
                  "Clear weather lost snow on exit");
            WorldSave reopened(root,cfg,true);
            Check(reopened.Config().slot==snowy.slot && !WorldSave(root,cfg,false).TakeSnow().depth,
                  "Snow leaked into an older slot");
            TerrainStream restored(reopened.Config());
            restored.RestoreEdits(reopened.Config(),reopened.TakeEdits());
            Weather resumed;
            resumed.Configure(reopened.Config().weather);
            resumed.RestoreSnow(reopened.TakeSnow());
            Check(reopened.Flush(restored,camera,resumed.Snow()) &&
                  WorldSave(root,snowy,false).TakeSnow().local==before,"Save before generation lost local depths");
            VoxelWorld loaded{{-1,0,0},{0,1,0}};
            restored.Reload(loaded);
            FinishGeneration(restored,loaded);
            resumed.Publish(loaded,restored);
            run(resumed,3);
            Check(roof(resumed,-2)==thick && roof(resumed,-1)==thin && !roof(resumed,0),
                  "Reload changed the snow on a roof");
            snowy.weather.mode=Precipitation::Rain;
            restored.UpdateView(snowy);
            resumed.Configure(snowy.weather);
            run(resumed,12);
            const auto partial=roof(resumed,-2);
            Check(partial<thick && partial>0 && reopened.Flush(restored,camera,resumed.Snow()),
                  "Cannot save during rain");
            WorldSave thaw(root,snowy,false);
            Check(thaw.TakeSnow().depth==partial,"Restart lost the partial thaw");
            const auto intact=ReadFileBytes(path);
            Check(!thaw.Flush(restored,camera,{Weather::MaxSnowDepth+1}) && ReadFileBytes(path)==intact,
                  "Invalid snow depth replaced a good save");
            run(resumed,120);
            reopened.Update(restored,camera,resumed.Snow(),false,Clock::now()+WorldSave::Interval);
            Check(reopened.Busy() && resumed.Snow().local.empty() && resumed.Snow().depth==0 &&
                  reopened.Flush(restored,camera,resumed.Snow()) && ReadFileBytes(path)[4]==1 &&
                  !WorldSave(root,snowy,false).TakeSnow().depth,"Melted snow returned after restart");
        }
        const auto good=ReadFileBytes(file);
        Check(good[4]==1,"Unnecessary migration of original save");
        auto changed=good;
        changed[changed.size()/2]^=1;
        for (const auto& data : {good.substr(0,7),good.substr(0,good.size()-2),changed}) {
            WriteFileBytes(file,data);
            Reject([&]{ WorldSave invalid(root,cfg,false); });
            Check(ReadFileBytes(file)==data,"Corrupt save was overwritten");
        }
        // A well-checksummed but unsupported format must still be refused.
        auto future=good;
        future[4]=4;
        unsigned crc=~0u;
        for (size_t i=0;i<future.size()-4;++i) {
            crc^=static_cast<unsigned char>(future[i]);
            for (int bit=0;bit<8;++bit) crc=(crc>>1)^((crc&1)?0xedb88320u:0);
        }
        for (int i=0;i<4;++i) future[future.size()-4+i]=char((~crc)>>(8*i));
        WriteFileBytes(file,future);
        Reject([&]{ WorldSave invalid(root,cfg,false); });
        Check(ReadFileBytes(file)==future,"Incompatible save was replaced");
        fs::rename(file,temp);
        Reject([&]{ WorldSave invalid(root,cfg,false); });
        Check(!fs::exists(file) && ReadFileBytes(temp)==future,"Incomplete first commit was replaced");
        WriteFileBytes(root/"last","damaged");
        Reject([&]{ WorldSave invalid(root,cfg,true); });
    }
}
