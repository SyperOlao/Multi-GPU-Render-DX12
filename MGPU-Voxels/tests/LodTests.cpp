#include "Surface.h"
#include "App/VoxelOptions.h"
#include "Voxels/MeshScheduler.h"
#include "Rendering/WaterSurface.h"
#include <iostream>

namespace VoxelTest {
    namespace {
        constexpr int n=VoxelChunk::Size;
        using Type=BlockType;

        void TestLevels() {
            int level=0;
            for (auto [x,want] : {std::pair{2,0},{3,0},{4,1},{3,1},{2,0},{6,1},{7,2},
                                  {6,2},{5,1},{6,1},{7,2},{0,0}}) {
                level=ChunkLod::Select({-3,1,7},{-3-x,1,7},level,2);
                Check(level==want,"LOD hysteresis");
            }
            const ChunkCoord a{},b{1,0,0},c{2,0,0};
            const auto target=[](ChunkCoord) { return 0; };
            const auto visible=[&](ChunkCoord q) { return q==a || q==b || q==c ? 2 : 1; };
            std::set<ChunkCoord> ready{a,b};
            ChunkLod::FilterReady(ready,target,visible);
            Check(ready.empty(),"Swapped against an unfinished level 2 neighbor");
            ready={a,b,c};
            ChunkLod::FilterReady(ready,target,visible);
            Check(ready.size()==3,"Ready LOD component blocked itself");
        }

        void TestCollars() {
            VoxelChunk::Cells cells{};
            for (int i=0;i<VoxelChunk::Volume;++i) {
                const auto p=GlobalCell({},i);
                cells[i]=p.y<5+(p.x+p.z)%4 ? Type::Stone : Type::Air;
                if (p.y==9 && p.x<4) cells[i]=Type::Water;
            }
            const auto source=VoxelChunk::Pack(cells);
            const auto full=VoxelMesher::BuildBinaryGreedy({source}).Indices32.size();
            for (int level : {1,2}) {
                const ChunkLod lod{level};
                const auto proxy=lod.Reduce(source);
                Check(proxy==lod.Reduce(source),"Order-dependent LOD");
                Check(VoxelMesher::BuildWater({proxy})==VoxelMesher::BuildWater({source}),
                      "A dry coarse block covered a water face");
                Check(VoxelMesher::BuildBinaryGreedy({proxy}).Indices32.size()<full,"No LOD reduction");
                for (int i=0;i<VoxelChunk::Volume;++i) {
                    const auto p=GlobalCell({},i);
                    const auto t=proxy.GetBlock(p.x,p.y,p.z);
                    if (std::min({p.x,p.y,p.z})==0 || std::max({p.x,p.y,p.z})==n-1)
                        Check(t==cells[i],"Coarsening modified a shared boundary");
                    Check((t==Type::Water)==(cells[i]==Type::Water),"LOD moved a waterline");
                }
                // Compare every oriented unit face against an independently
                // meshed pair of actual render palettes on each axis.
                const auto finer=ChunkLod{level-1}.Reduce(source);
                for (int axis=0;axis<3;++axis) {
                    const ChunkCoord q{axis==0,axis==1,axis==2};
                    VoxelWorld expected{{},q}, actual{{},q};
                    expected.Replace({},finer);
                    expected.Replace(q,proxy);
                    actual.Replace({},source);
                    actual.Replace(q,source);
                    const int d=level==1 ? -3 : -6;
                    actual.SelectLods({q.x*d,q.y*d,q.z*d},2,-64,79);
                    for (auto c : {ChunkCoord{},q}) {
                        VoxelChunk scratch;
                        const auto mesh=actual.MeshNeighbors(c,scratch);
                        const auto ref=expected.Neighbors(c);
                        Check(mesh.center==ref.center &&
                              Faces(VoxelMesher::BuildBinaryGreedy(mesh),mesh.center)==
                              Faces(VoxelMesher::BuildCulling(ref),ref.center),"Missing or duplicate seam faces");
                    }
                    actual.SetLoading(q,true);
                    Check(!actual.EdgesReady({}),"Unknown neighbor treated as a finished seam");
                }
            }
        }

        void TestRoute() {
            auto cfg=Common::VoxelOptions::Parse("--seed 17").config;
            cfg.view.radiusXZ=8;
            cfg.view.radiusY=1;
            const ChunkCoord center{-3,0,2};
            VoxelWorld world{center,center};
            TerrainStream stream(cfg);
            stream.Reload(world);
            stream.Follow(world,center);
            FinishGeneration(stream,world);
            const Cell marker{-42,13,38};
            const auto before=world.GetBlock(marker);
            const auto placed=before==Type::Ore ? Type::Snow : Type::Ore;
            Check(stream.Edit(world,marker,placed),"Near edit");
            Check(stream.Edit(world,Lake,Type::Air),"Lake seam edit");
            const auto exact=world.Chunks().at(center).blocks;
            for (int dx : {0,4,7,6,5,3,2,7,0}) {
                stream.Follow(world,{center.x+dx,center.y,center.z});
                FinishGeneration(stream,world);
                const auto& state=world.Chunks().at(center);
                VoxelChunk scratch;
                const auto proxy=world.MeshNeighbors(center,scratch);
                Check(exact==state.blocks && proxy.center.GetBlock(6,13,6)==placed &&
                      proxy.center.GetBlock(0,7,0)==Type::Air,"Edited feature lost across LOD change");
                if (!dx) Check(!state.lod.level && proxy.center==exact,"Did not restore full detail");
                for (const auto& [c,s] : world.Chunks()) for (auto q : {ChunkCoord{c.x+1,c.y,c.z},
                        ChunkCoord{c.x,c.y+1,c.z},ChunkCoord{c.x,c.y,c.z+1}})
                    if (world.Bounds().Contains(q))
                        Check(std::abs(s.lod.level-world.Chunks().at(q).lod.level)<=1,"Skipped neighboring LOD");
            }
            std::size_t full=0,reduced=0;
            for (const auto& [c,state] : world.Chunks()) {
                VoxelChunk scratch;
                full+=VoxelMesher::BuildBinaryGreedy(world.Neighbors(c)).Indices32.size()/6;
                reduced+=VoxelMesher::BuildBinaryGreedy(world.MeshNeighbors(c,scratch)).Indices32.size()/6;
            }
            std::cout << "seed 17, radius 8x1, quads full=" << full << " auto=" << reduced << '\n';
            Check(reduced<full,"More geometry than reference terrain");
            const auto outer=std::find_if(world.Chunks().begin(),world.Chunks().end(),[](const auto& pair) {
                return pair.second.lod.level==2 && !ChunkLod::Invariant(pair.second.blocks);
            });
            Check(outer!=world.Chunks().end(),"No coarse terrain fixture");
            const auto old=world.Version(outer->first);
            cfg.view.lod=1;
            stream.UpdateView(cfg);
            stream.Follow(world,center);
            Check(world.LodCounts()[0]==world.Chunks().size() && !(old==world.Version(old.coord)),
                  "Full-detail control accepted a stale LOD mesh");

            // Discard both the prefetch ring and the edited chunk under pressure.
            const auto saved=stream.ProtectedMemory();
            auto budget=stream.Budget();
            budget.limit.vram=StreamBudget::Fixed.vram+27*StreamBudget::Page;
            stream.SetBudget(budget);
            stream.Follow(world,{50,0,-60});
            FinishGeneration(stream,world,true);
            Check(stream.Plan().radius==1 && !stream.Plan().prefetch && stream.Cached()==0 &&
                  stream.Config().view.radiusXZ==8 && saved.ram && !stream.Edits().empty(),"Budget eviction lost deltas");
            stream.SetBudget({});
            cfg.view.lod=0;
            stream.UpdateView(cfg);
            stream.Follow(world,{center.x+7,0,center.z});
            FinishGeneration(stream,world);
            VoxelChunk scratch;
            Check(world.MeshNeighbors(center,scratch).center.GetBlock(6,13,6)==placed,"Reload lost edited LOD");
            stream.Follow(world,center);
            FinishGeneration(stream,world);
            Check(world.Chunks().at(center).blocks==exact,"Return after pressure lost original blocks");
        }

        void TestBudget() {
            StreamBudget budget;
            ViewSettings view;
            view.radiusXZ=8;
            budget.limit.ram=StreamBudget::Reserve(8,5,7,false).ram;
            const auto active=budget.Fit(view,5,7,{});
            Check(!active.prefetch && active.radius==8,"Reduced distance before cancelling prefetch");
            const auto smaller=budget.Fit(view,5,7,{1,0});
            Check(!smaller.prefetch && smaller.radius<8 && smaller.reserve.Fits(budget.limit),"RAM limit");
            const auto options=Common::VoxelOptions::Parse("--ram-mib 128 --vram-mib 64");
            budget.limit=options.limits;
            view.radiusXZ=128;
            for (bool gpu : {false,true}) {
                budget.gpu=gpu;
                const auto plan=budget.Fit(view,9,11,{});
                const auto count=ViewSettings::WindowSize(plan.radius,4);
                Check(!plan.prefetch && plan.radius>0 && plan.reserve.ram<=128*StreamBudget::MiB &&
                      plan.reserve.vram+count*(gpu ? 1 : 2)*StreamBudget::Page<=64*StreamBudget::MiB,
                      "Maximum window exceeds terrain budget");
                budget.gpuGeneration=true;
                const auto generated=budget.Fit(view,9,11,{});
                const auto slots=ViewSettings::WindowSize(generated.radius,4);
                Check(!generated.prefetch && generated.reserve.vram>=slots*StreamBudget::Page &&
                      generated.reserve.vram+slots*(gpu ? 1 : 2)*StreamBudget::Page<=budget.limit.vram,
                      "GPU block pages missing from terrain budget");
                budget.gpuGeneration=false;
            }
        }
    }

    void TestLod() {
        TestLevels();
        TestCollars();
        TestBudget();
        TestRoute();
    }
}
