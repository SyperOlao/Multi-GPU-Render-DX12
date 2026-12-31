#include "Weather.h"
#include "VoxelRaycast.h"
#include "TerrainFeatures.h"
#include <algorithm>
#include <cmath>

namespace Voxels {
    namespace {
        using Vec = DirectX::SimpleMath::Vector3;
        using Kind = EffectKind;
        constexpr float Dt = float(Weather::Step), Tau = 6.283185307f;
        constexpr float Radius = 23.f;
        float Clamp(float x) { return std::clamp(x,0.f,1.f); }
        bool Falling(Kind k) { return k == Kind::Rain || k == Kind::Snow; }
        Vec Offset(Cell a, Cell b) {
            return {float(int64_t(a.x)-b.x),float(a.y-b.y),float(int64_t(a.z)-b.z)};
        }
        float Horizontal(Vec a) { return a.x*a.x + a.z*a.z; }
    }

    void Weather::Reset() {
        RestoreSnow({});
    }

    void Weather::RestoreSnow(SnowState state) {
        Suspend();
        state.revision=pack_.revision+(pack_.depth>0 || state.depth>0);
        pack_=std::move(state);
    }

    void Weather::Suspend() {
        snapshot_.reset();
        columns_.clear();
        width_ = depth_ = 0;
        particles_.clear();
        sprites_.clear();
        cover_.clear();
        births_.clear();
        falls_.clear();
        impacts_.clear();
        routes_.clear();
        routeBytes_=0;
        elapsed_ = emission_ = density_ = snow_ = 0;
        ticks_ = 0;
        climateReady_ = false;
    }

    void Weather::Configure(WeatherSettings options) {
        if (options.mode != options_.mode || !options.intensity || !options.waterfalls) {
            particles_.erase(std::remove_if(particles_.begin(),particles_.end(),[&](const Particle& p) {
                return p.waterfall ? !options.waterfalls : !options.intensity || options.mode != options_.mode;
            }),particles_.end());
        }
        if (options.mode != options_.mode || (!options_.intensity && options.intensity)) {
            climateReady_ = false;
            emission_ = 0;
        }
        const bool changed = options.waterfalls != options_.waterfalls;
        options_ = options;
        if (!options.Enabled()) {
            sprites_.clear();
            if (pack_.depth==0) Reset();
        }
        if (changed && snapshot_) FindFalls();
    }

    Weather::Column* Weather::At(int x,int z) {
        const auto i = int64_t(x)-origin_.x, j = int64_t(z)-origin_.z;
        if (i<0 || j<0 || i>=width_ || j>=depth_) return nullptr;
        return &columns_[i*depth_+j];
    }

    Weather::Column* Weather::Below(Vec p) {
        if (p.x<-.5f || p.z<-.5f || p.x>=width_-.5f || p.z>=depth_-.5f) return nullptr;
        const int x = int(std::floor(p.x+.5f)), z = int(std::floor(p.z+.5f));
        return &columns_[x*depth_+z];
    }

    float Weather::Surface(Vec p, Column& column) const {
        if (column.material!=BlockType::Water || snapshot_->PartialWater().empty())
            return column.top+.5f+column.snowDepth;
        const int x = int(std::floor(p.x+.5f)), z = int(std::floor(p.z+.5f));
        // Foam, rings and spray frequently sample the same landing cell.
        // All four corners stay fixed until the collision snapshot changes.
        if (column.surfaceVersion!=surfaceVersion_) {
            const int a=origin_.x+x, b=origin_.z+z;
            for (int i=0;i<4;++i)
                column.drops[i]=static_cast<std::uint8_t>(
                    snapshot_->WaterDrop({a+(i&1),column.top,b+(i>>1)}));
            column.surfaceVersion=surfaceVersion_;
        }
        const float u=p.x+.5f-x, v=p.z+.5f-z;
        const auto d=column.drops;
        const float lo=std::min(u,v), hi=std::max(u,v);
        return column.top+.5f-(d[0]*(1-hi)+d[u>v ? 1 : 2]*(hi-lo)+d[3]*lo)/128.f;
    }

    bool Weather::PublishChanges(const VoxelWorld& world,const TerrainStream& terrain,
                               const std::vector<Cell>& changes) {
        // The procedural climate and obstacles above the window have not
        // changed. Refresh edited columns for solid blocks and fluid alike.
        std::set<std::pair<int,int>> owners;
        std::set<ChunkCoord> modified;
        for (Cell p : changes) {
            auto* column=At(p.x,p.z);
            if (!column) continue;
            auto& col=*column;
            const auto type=world.BaseBlock(p);
            const bool materialChanged=snapshot_->BaseBlock(p)!=type;
            const auto level=type==BlockType::Water ? world.WaterLevel(p) : 0;
            const bool samePool=p.y==col.top && type==BlockType::Water && col.material==type;
            const bool wasSpring=samePool && p.y>world_.seaLevel &&
                                 snapshot_->WaterLevel(p)==VoxelWorld::FullWater;
            if (!snapshot_->SetBlock(p,type,level)) continue;
            // A ledge under a roof can divert a lower cascade even when
            // neither the highest obstacle nor the source has moved.
            if (materialChanged && !routes_.empty()) modified.insert(Locate(p).chunk);
            // A fractional change inside a pool can move the landing height,
            // but only a full raised cell can start or stop a spring.
            if (samePool && (p.y<=world_.seaLevel || wasSpring==(level==VoxelWorld::FullWater))) continue;
            if (p.y < col.top) continue;
            col.top = p.y;
            col.material = type;
            while (col.material==BlockType::Air && col.top>floor_)
                col.material = world.BaseBlock({p.x,--col.top,p.z});
            if (col.material==BlockType::Air) col.top = floor_-1;
            ClearSurface(p.x,p.z,col);
            if (!terrain.Columns(Locate(p).chunk)) col.ground = col.top;
            if (!options_.waterfalls) continue;
            // A spring in the next chunk can land on this column.
            for (int d : {-1,0,1}) {
                owners.emplace(ChunkIndex(p.x+d),ChunkIndex(p.z));
                owners.emplace(ChunkIndex(p.x),ChunkIndex(p.z+d));
            }
        }
        bool reroute=false;
        if (!modified.empty()) for (auto& [source,route] : routes_) {
            for (const auto c : route.sampled) if (modified.count(c)) {
                route.dirty=reroute=true;
                break;
            }
        }
        if (owners.empty()) return reroute;
        falls_.erase(std::remove_if(falls_.begin(),falls_.end(),[&](const Waterfall& f) {
            return owners.count({ChunkIndex(f.source.x),ChunkIndex(f.source.z)})!=0;
        }),falls_.end());
        for (const auto& [cx,cz] : owners)
            if (At(cx*VoxelChunk::Size,cz*VoxelChunk::Size)) FindFall(cx,cz);
        return true;
    }

    void Weather::Publish(VoxelWorld& world,const TerrainStream& terrain,
                          const std::vector<Cell>& changes,bool streaming,std::vector<Cell>* changedWater) {
        if (PublishTerrain(world,terrain,changes,streaming) ||
            (routes_.empty() && (!world.Waterfalls().empty() || !falls_.empty())))
            UpdateWaterfalls(world,changedWater);
    }

    bool Weather::PublishTerrain(const VoxelWorld& world,const TerrainStream& terrain,
                                 const std::vector<Cell>& changes,bool streaming) {
        const auto& w = terrain.Config().world;
        if (snapshot_ && (!(world_ == w) || snapshot_->WorldId()!=world.WorldId())) Reset();
        if ((!options_.Enabled() && pack_.depth==0) || terrain.Config().stage6) { Reset(); return true; }
        // Edits can affect the corner of a diagonally adjacent column.
        ++surfaceVersion_;
        constexpr int n = VoxelChunk::Size;
        auto bounds=world.Bounds();
        if (streaming) {
            // Spray is culled beyond 50 blocks. Even at the edge of the
            // camera chunk four neighbors cover all collisions and springs.
            const int trimX=std::max(0,(bounds.last.x-bounds.first.x)/2-4);
            const int trimZ=std::max(0,(bounds.last.z-bounds.first.z)/2-4);
            bounds.first.x+=trimX; bounds.last.x-=trimX;
            bounds.first.z+=trimZ; bounds.last.z-=trimZ;
        }
        if (snapshot_ && !changes.empty() && snapshot_->Bounds()==bounds)
            return PublishChanges(world,terrain,changes);
        if (!snapshot_) rng_.seed(w.seed ^ 0xacf9476du);
        world_ = w;
        const auto low = FirstCell(bounds.first);
        const auto high = FirstCell({bounds.last.x+1,bounds.last.y+1,bounds.last.z+1});
        const Cell next{low.x,0,low.z};
        previousEye_ += Offset(origin_,next);
        for (auto& p : particles_) p.p += Offset(origin_,next);

        const auto previous=origin_;
        const int oldWidth=width_;
        const int oldDepth=depth_;
        const bool overlap=snapshot_ && snapshot_->Bounds().first.y==bounds.first.y &&
            snapshot_->Bounds().last.y==bounds.last.y && !(snapshot_->Bounds()==bounds);
        auto oldColumns=std::move(columns_);
        std::set<std::pair<int,int>> changed;
        origin_ = next;
        width_ = high.x-low.x;
        depth_ = high.z-low.z;
        floor_ = std::max(low.y,w.minY);
        ceiling_ = std::min(high.y-1,w.maxY);
        columns_.assign(width_*depth_,{floor_-1,floor_-1,BlockType::Air,128,128,true});
        // Inspect only the highest non-empty layer of each column and skip
        // uniform air chunks. Mesh publication, not every tick, updates roofs.
        for (int cx=bounds.first.x; cx<=bounds.last.x; ++cx)
            for (int cz=bounds.first.z; cz<=bounds.last.z; ++cz) {
                // Reuse a column only when every layer is still the exact
                // same resident terrain. A changed fractional level can also
                // start or stop a spring without changing block IDs.
                bool reuse=overlap && snapshot_->Bounds().Contains({cx,bounds.first.y,cz});
                for (int y=bounds.first.y;reuse && y<=bounds.last.y;++y) {
                    const ChunkCoord c{cx,y,cz};
                    const auto& a=world.Chunks().at(c);
                    const auto& b=snapshot_->Chunks().at(c);
                    reuse=a.generation==b.generation && !a.loading && !b.loading && a.blocks==b.blocks &&
                          !world.PartialWater().count(c) && !snapshot_->PartialWater().count(c);
                }
                if (reuse) {
                    for (int x=cx*n;x<(cx+1)*n;++x)
                        std::copy_n(&oldColumns[(x-previous.x)*oldDepth+(cz*n-previous.z)],n,At(x,cz*n));
                    continue;
                }
                if (overlap) changed.emplace(cx,cz);
                const auto tile = terrain.Columns({cx,0,cz});
                for (int cy=bounds.last.y; cy>=bounds.first.y; --cy) {
                    const auto& chunk = world.Chunks().at({cx,cy,cz});
                    if (chunk.blocks.Empty() && !chunk.loading) continue;
                    for (int x=0;x<n;++x) for (int z=0;z<n;++z) {
                        auto& col = *At(cx*n+x,cz*n+z);
                        if (col.top>=floor_ || !col.known) continue;
                        if (chunk.loading) { col.known=false; continue; }
                        for (int y=n-1;y>=0;--y) {
                            const auto type = chunk.blocks.GetBlock(x,y,z);
                            if (type==BlockType::Air) continue;
                            col.top = cy*n+y;
                            col.material = type;
                            break;
                        }
                    }
                }
                for (int x=0;x<n;++x) for (int z=0;z<n;++z) {
                    auto& col = *At(cx*n+x,cz*n+z);
                    col.ground = col.top;
                    if (!tile) continue;
                    const auto& c = tile->At(x,z);
                    col.ground = w.HasWater() ? std::max<int>(c.y,w.seaLevel) : c.y;
                    col.temperature = c.temperature;
                    col.humidity = c.humidity;
                    // If the visible window ends inside possible terrain, a
                    // missing roof cannot be assumed to be sky.
                    int possible = col.ground;
                    if (w.HasFeatures() && ceiling_ < w.seaLevel+w.amplitude+TerrainFeatures::MaxPlantHeight)
                        possible = std::max(possible,int(c.y)+TerrainFeatures::MaxPlantHeight);
                    if (ceiling_ < std::min(w.maxY,possible)) col.known = false;
                }
            }
        for (const auto cell : terrain.ObstaclesAbove(bounds))
            At(cell.x,cell.z)->known = false;
        // A full publication can contain edits too. Only compare surfaces
        // known in both windows. The first publication uses the saved depths.
        if (pack_.depth>0 && snapshot_) {
            for (int x=0;x<width_;++x) for (int z=0;z<depth_;++z) {
                auto& col=columns_[x*depth_+z];
                if (!col.known) continue;
                const auto i=int64_t(origin_.x)+x-previous.x, j=int64_t(origin_.z)+z-previous.z;
                if (i<0 || j<0 || i>=oldWidth || j>=oldDepth) continue;
                const auto& old=oldColumns[i*oldDepth+j];
                // A vertical window change can hide the surface entirely.
                if (old.known && old.material!=BlockType::Air && old.top>=floor_ && old.top<=ceiling_ &&
                    (old.top!=col.top || old.material!=col.material))
                    ClearSurface(origin_.x+x,origin_.z+z,col);
            }
        }
        if (pack_.depth>0) ApplySnow();
        const auto oldBounds=snapshot_ ? snapshot_->Bounds() : bounds;
        snapshot_.emplace(world,bounds);
        if (!overlap || !options_.waterfalls) {
            FindFalls();
            return true;
        }
        // A previously blocked exit may now be loaded, or an entire
        // downstream shelf may have left the window while its source stayed.
        for (auto& [source,route] : routes_) {
            for (auto c : route.sampled)
                if (oldBounds.Contains(c)!=bounds.Contains(c) || changed.count({c.x,c.z})) {
                    route.dirty=true;
                    break;
                }
        }
        // Springs can cross a single horizontal cell. Refresh both sides of
        // new strips as well as former owners whose landing just unloaded.
        const auto refresh = [&](int x,int z) {
            if (changed.count({x,z})) return true;
            for (int d : {-1,1}) {
                for (auto c : {ChunkCoord{x+d,bounds.first.y,z},ChunkCoord{x,bounds.first.y,z+d}})
                    if (changed.count({c.x,c.z}) || oldBounds.Contains(c)!=bounds.Contains(c)) return true;
            }
            return false;
        };
        falls_.erase(std::remove_if(falls_.begin(),falls_.end(),[&](const Waterfall& f) {
            return !At(f.source.x,f.source.z) || refresh(ChunkIndex(f.source.x),ChunkIndex(f.source.z));
        }),falls_.end());
        for (int x=bounds.first.x;x<=bounds.last.x;++x)
            for (int z=bounds.first.z;z<=bounds.last.z;++z)
                if (refresh(x,z)) FindFall(x,z);
        return true;
    }

    void Weather::FindFalls() {
        falls_.clear();
        impacts_.clear();
        routes_.clear();
        routeBytes_=0;
        if (!options_.waterfalls) return;
        const auto bounds = snapshot_->Bounds();
        for (int cx=bounds.first.x;cx<=bounds.last.x;++cx)
            for (int cz=bounds.first.z;cz<=bounds.last.z;++cz) FindFall(cx,cz);
    }

    void Weather::FindFall(int cx, int cz) {
        // Anchor a natural spring to a generated ledge, one per owner chunk.
        // Changes to the landing column shorten the same fall instead of
        // choosing a different random spring. Raised water is a manual source.
        constexpr int n = VoxelChunk::Size;
        constexpr int directions[][2] = {{1,0},{-1,0},{0,1},{0,-1}};
        std::optional<Waterfall> best;
        unsigned score = 0;
        for (int i=0;i<n;++i) for (int j=0;j<n;++j) {
            const int x=cx*n+i, z=cz*n+j;
            const auto& a = *At(x,z);
            if (!a.known || a.top<floor_ || a.material==BlockType::Leaves || a.material==BlockType::Wood)
                continue;
            const bool manual = a.material==BlockType::Water && a.top>world_.seaLevel &&
                                snapshot_->WaterLevel({x,a.top,z})==VoxelWorld::FullWater;
            if (!manual && (a.top!=a.ground || a.material==BlockType::Water)) continue;
            for (const auto& d : directions) {
                const int u = x+d[0], v = z+d[1];
                const auto b = At(u,v);
                if (!b || !b->known || b->top<floor_) continue;
                const int drop = a.top-b->ground;
                if (drop<(manual ? 2 : 4)) continue;
                const auto hash = world_.Sample(NoiseDomain::Springs,x,d[0]+2*d[1],z);
                // Prefer tall cliffs over a pool. Dry ledges get fewer springs.
                const bool pool = b->ground==world_.seaLevel && world_.HasWater();
                if (!manual && !pool && hash%11!=0) continue;
                const unsigned priority = (manual ? 1u<<30 : 0u) + (pool ? 1u<<29 : 0u)
                    + unsigned(std::min(32,drop))*4096 + (hash & 16383u);
                if (priority<=score) continue;
                score = priority;
                best = Waterfall{{x,a.top,z},{u,b->top,v},b->material};
            }
        }
        if (best && best->Drop()>0) falls_.push_back(*best);
    }

    void Weather::UpdateWaterfalls(VoxelWorld& world,std::vector<Cell>* changed) {
        VoxelWorld::WaterLevels patches;
        const auto invalidate=[&](const auto& layers) {
            for (const auto& [c,cells] : layers) patches.try_emplace(c);
        };
        // A reset or a new snapshot can inherit water from the previous window.
        if (routes_.empty()) invalidate(world.Waterfalls());
        for (const auto& f : falls_) {
            auto& route=routes_[f.source];
            if (route.dirty || !(route.impact==f.impact)) {
                invalidate(route.water);
                route.water.clear();
                route.impacts.clear();
                route.sampled.clear();
                route.impact=f.impact;
                TraceFall(f,route);
                route.dirty=false;
                invalidate(route.water);
            }
            route.active=true;
        }
        for (auto it=routes_.begin();it!=routes_.end();) {
            if (!it->second.active) {
                invalidate(it->second.water);
                it=routes_.erase(it);
            } else {
                it->second.active=false;
                ++it;
            }
        }
        if (patches.empty()) return;
        routeBytes_=routes_.size()*sizeof(decltype(routes_)::value_type);
        // Compose only affected chunks. A shared stream survives removal of
        // either source and produces one splash at each landing.
        impacts_.clear();
        std::set<Cell> landed;
        for (const auto& f : falls_) {
            const auto& route=routes_.at(f.source);
            routeBytes_+=route.sampled.capacity()*sizeof(ChunkCoord)+route.impacts.capacity()*sizeof(Waterfall);
            for (const auto& hit : route.impacts)
                if (landed.insert(hit.impact).second) impacts_.push_back(hit);
            for (const auto& [c,cells] : route.water) {
                routeBytes_+=sizeof(decltype(route.water)::value_type)+cells.capacity()*sizeof(FallRoute::Entry);
                const auto it=patches.find(c);
                if (it==patches.end()) continue;
                auto& out=it->second;
                if (out.empty()) out.insert(cells.begin(),cells.end());
                else for (const auto& [index,level] : cells) {
                    auto& value=out[index];
                    value=std::max(value,level);
                }
            }
        }
        world.UpdateWaterfalls(std::move(patches),changed);
    }

    void Weather::TraceFall(const Waterfall& f,FallRoute& route) const {
        constexpr int full=VoxelWorld::FullWater, step=full/8;
        constexpr int directions[][2]={{1,0},{-1,0},{0,1},{0,-1}};
        // Missing chunks are neither open drains nor shelves to spread over.
        const VoxelChunk* blocks=nullptr;
        ChunkCoord last{};
        const auto block=[&](Cell p) -> std::optional<BlockType> {
            if (p.y<floor_ || p.y>ceiling_) return {};
            const auto [c,q]=Locate(p);
            if (route.sampled.empty() || !(last==c)) {
                last=c;
                if (std::find(route.sampled.begin(),route.sampled.end(),c)==route.sampled.end())
                    route.sampled.push_back(c);
                const auto it=snapshot_->Chunks().find(c);
                blocks=it==snapshot_->Chunks().end() || it->second.loading ? nullptr : &it->second.blocks;
            }
            if (!blocks) return {};
            return blocks->GetBlock(q.x,q.y,q.z);
        };
        struct Flow { Cell p; int level; };
        std::vector<Flow> pending;
        // A strip can introduce many cascades at once. Use direct indexing
        // while tracing one spring, then cache just its occupied cells.
        using Levels=std::array<std::uint8_t,VoxelChunk::Volume>;
        std::map<ChunkCoord,Levels> layers;
        const auto fill=[&](Cell p,int level) {
            const auto [c,local]=Locate(p);
            auto& current=layers[c][CellIndex(local)];
            if (current>=level) return false;
            current=static_cast<std::uint8_t>(level);
            return true;
        };
        // A rocky spring starts on top of its ledge. A raised pool
        // already owns that cell, and spills at its own surface level.
        Cell lip=f.source;
        if (block(lip)!=BlockType::Water && lip.y<ceiling_) {
            ++lip.y;
            if (block(lip)!=BlockType::Air) return;
            fill(lip,full);
        }
        const Cell first{f.impact.x,lip.y,f.impact.z};
        if (block(first)==BlockType::Air) pending.push_back({first,full-step});
        for (std::size_t i=0;i<pending.size();++i) {
            auto [p,level]=pending[i];
            if (!fill(p,level)) continue;
            const Cell start=p;
            // Fill the entire vertical run before turning. Falling water
            // regains its full head and never fans out in mid-air.
            auto target=block({p.x,p.y-1,p.z});
            while (target==BlockType::Air) {
                if (!fill({p.x,p.y-1,p.z},full)) break;
                --p.y;
                level=full;
                target=block({p.x,p.y-1,p.z});
            }
            if (!target || target==BlockType::Air) continue;
            const Cell below{p.x,p.y-1,p.z};
            if (start.y>p.y) route.impacts.push_back({start,below,*target});
            if (target==BlockType::Water || level<=step) continue;
            // Prefer an open drop. On a shelf spread across face neighbors,
            // losing one eighth per step, until an edge or a wall is met.
            Cell outlets[4];
            int count=0;
            bool spilling=false;
            for (const auto& d : directions) {
                const Cell q{p.x+d[0],p.y,p.z+d[1]};
                if (block(q)!=BlockType::Air) continue;
                const auto under=block({q.x,q.y-1,q.z});
                if (!under) continue;
                const bool drop=under==BlockType::Air || under==BlockType::Water;
                if (drop && !spilling) { count=0; spilling=true; }
                if (drop==spilling) outlets[count++]=q;
            }
            for (int j=0;j<count;++j) pending.push_back({outlets[j],level-step});
        }
        for (const auto& [c,levels] : layers) {
            auto& cells=route.water[c];
            for (int i=0;i<VoxelChunk::Volume;++i)
                if (levels[i]) cells.emplace_back(static_cast<std::uint16_t>(i),levels[i]);
        }
    }

    void Weather::Emit(Particle p) {
        if (births_.size()<MaxParticles) births_.push_back(p);
    }

    void Weather::Splash(Vec p,bool water,int drop) {
        const bool fall = drop>0;
        const float strength = std::sqrt(float(std::min(drop,32)));
        if (water) {
            Emit({p,{},0,fall ? 1.15f : .52f,fall ? .9f : .34f,Random(),Kind::Ring,fall});
            if (fall) Emit({p,{},0,.64f,.58f+.08f*strength,Random(),Kind::Foam,true});
        }
        const int count = fall ? 3+int(2*strength) : water ? 0 : 1;
        for (int i=0;i<count;++i) {
            const float a=Tau*Random(), speed=(.45f+Random())*(fall ? 1.1f+.35f*strength : .8f);
            const float up = (fall ? 2.4f+strength : 1.8f)*(.45f+.65f*Random());
            Emit({p,{std::cos(a)*speed,up,std::sin(a)*speed},0,fall ? .85f : .24f,
                  (fall ? .055f : .025f)*(.5f+Random()),Random(),Kind::Spray,fall});
        }
    }

    void Weather::Precipitate(Vec eye,Vec wind,bool start) {
        const auto disk = [&] {
            const float a=Tau*Random(), r=Radius*std::sqrt(Random());
            return eye + Vec{std::cos(a)*r,0,std::sin(a)*r};
        };
        const auto spawn = [&](Vec p, bool flake, float fallTime) {
            const auto c = Below(p);
            if (!c || !c->known) return;
            const float speed = flake ? 1.7f+1.6f*Random() : 23+11*Random();
            p.y = std::min(float(ceiling_)+.4f,std::max(eye.y+9,c->top+5.f)+Random()*3) - speed*fallTime;
            if (p.y<=c->top+.55f+c->snowDepth) return;
            const float size = flake ? .038f+.066f*Random() : .009f+.009f*Random();
            Emit({p,wind+Vec{0,-speed,0},0,flake ? 15.f : 3.f,size,Random(),flake ? Kind::Snow : Kind::Rain,false});
        };
        const float rate = 36.f*options_.intensity*density_;
        constexpr float snowRate = .18f; // Slower flakes stay aloft longer.

        // Fill the airborne column on activation, then only its incoming
        // edge. Otherwise the camera can outrun the slower snow in flight.
        const Vec shift = eye - previousEye_ - wind*Dt;
        const float travel = std::sqrt(Horizontal(shift));
        const bool full = start || travel>=2*Radius;
        if (full || travel>0) {
            const float fraction = full ? 1.f : 4*travel/(Tau*Radius);
            const auto seed = [&](bool flake, float count, float duration) {
                const int samples = int(count*duration*fraction+Random());
                for (int i=0;i<samples;++i) {
                    Vec p;
                    if (full) p=disk();
                    else {
                        // Sweep the leading semicircle along the relative motion.
                        const float side = (2*Random()-1)*Radius;
                        const float front = std::sqrt(Radius*Radius-side*side);
                        const float d = front-travel*Random();
                        if (d < -front) continue;
                        p = eye + (shift*d + Vec{-shift.z,0,shift.x}*side)/travel;
                    }
                    spawn(p,flake,Random()*duration);
                }
            };
            seed(false,rate*(1-snow_),.65f);
            seed(true,rate*snow_*snowRate,7.f);
        }
        previousEye_=eye;
        emission_ += Dt*rate;
        while (emission_>=1) {
            emission_ -= 1;
            const bool flake = Random()<snow_;
            if (!flake || Random()<snowRate) spawn(disk(),flake,0);
        }
    }

    void Weather::ClearSurface(int x,int z,Column& col) {
        col.snowDepth=0;
        if (pack_.depth==0) return;
        if (col.CollectsSnow()) pack_.local[{x,z}]=0;
        else pack_.local.erase({x,z});
        ++pack_.revision;
    }

    void Weather::ApplySnow() {
        for (auto& col : columns_)
            col.snowDepth=col.CollectsSnow() ? pack_.depth : 0;
        for (const auto& [xz,depth] : pack_.local) {
            auto* col=At(xz.first,xz.second);
            if (col && col->CollectsSnow()) col->snowDepth=depth;
        }
    }

    void Weather::SettleSnow() {
        // Integrate precipitation, not visible sprite counts. The particle
        // budget, wind and camera speed must not change the rate of buildup.
        const float amount = Dt*Overcast()*(snow_*.025f - (1-snow_)*.055f);
        if (amount==0) return;
        const float depth=std::clamp(pack_.depth+amount,0.f,MaxSnowDepth);
        if (depth==pack_.depth && pack_.local.empty()) return;
        pack_.depth=depth;
        for (auto it=pack_.local.begin();it!=pack_.local.end();) {
            it->second=std::clamp(it->second+amount,0.f,MaxSnowDepth);
            if (it->second>=depth) it=pack_.local.erase(it);
            else ++it;
        }
        ++pack_.revision;
        ApplySnow();
    }

    void Weather::Tick(Vec eye) {
        ++ticks_;
        births_.clear();
        const auto mode = options_.mode;
        const bool automatic = mode==Precipitation::Auto;
        const auto climate = Below(eye);
        const float temperature = climate ? climate->temperature : 128.f;
        const float humidity = climate ? climate->humidity : 128.f;
        const float targetSnow = automatic ? Clamp((111-temperature)/54.f) : float(mode==Precipitation::Snow);
        const float probability = automatic ? Clamp((humidity-36)/170.f) : 1.f;
        const bool start = !climateReady_;
        const float blend = start ? 1.f : .025f;
        density_ += (probability-density_)*blend;
        snow_ += (targetSnow-snow_)*blend;
        climateReady_ = true;
        SettleSnow();
        const float angle = options_.windAngle*(Tau/360);
        const Vec wind = Vec{std::cos(angle),0,std::sin(angle)}*float(options_.windSpeed);
        if (mode!=Precipitation::Clear && options_.intensity) Precipitate(eye,wind,start);
        unsigned active = 0;
        for (const auto& f : impacts_) {
            const auto impact = Offset(f.impact,origin_);
            if (Horizontal(impact-eye)>48*48 || ++active>MaxFalls) continue;
            if (ticks_%3==0) {
                auto contact = impact+Vec{.64f*Random()-.32f,0,.64f*Random()-.32f};
                auto& col=*Below(contact);
                contact.y = (col.top==f.impact.y ? Surface(contact,col) : impact.y+.5f)+.025f;
                Splash(contact,f.target==BlockType::Water,f.Drop());
            }
        }

        // Test the whole swept segment, including when a step crosses a voxel.
        const auto expired = [&](Particle& p) {
            p.age += Dt;
            if (p.age>=p.life || Horizontal(p.p-eye)>(p.waterfall ? 50*50 : Radius*Radius)) return true;
            const auto c = Below(p.p);
            if (!c || !c->known) return true;
            if (p.kind!=Kind::Spray) {
                const float topY = p.p.y>c->top+.55f+c->snowDepth ? c->top+.5f+c->snowDepth : Surface(p.p,*c);
                if (Falling(p.kind) && p.p.y<=topY) return true;
                if (p.kind==Kind::Foam || p.kind==Kind::Ring)
                    return c->material!=BlockType::Water || std::abs(topY-p.p.y)>.05f;
                if (p.kind==Kind::Melt) return topY>p.p.y;
            }
            if (p.kind==Kind::Spray) p.velocity.y -= 19.f*Dt;
            else if (p.kind==Kind::Snow) {
                const float phase = p.age*(1.9f+10.f*p.size) + Tau*p.phase;
                p.velocity.x = wind.x + .68f*std::cos(phase);
                p.velocity.z = wind.z + .48f*std::sin(phase);
            } else {
                p.velocity.x = wind.x;
                p.velocity.z = wind.z;
            }
            const auto delta = p.velocity*Dt;
            const auto end=p.p+delta;
            const auto next=Below(end);
            const float bottom=std::min(p.p.y,end.y);
            // Check every column in the swept rectangle, including both
            // sides of a diagonal. Longer sweeps still take the exact path.
            const auto clear=[&](const Column* col) {
                return col && col->known && bottom>col->top+.5f+col->snowDepth;
            };
            if (clear(c) && (next==c || (clear(next) && std::abs(delta.x)<1 && std::abs(delta.z)<1 &&
                clear(Below({end.x,0,p.p.z})) && clear(Below({p.p.x,0,end.z}))))) {
                p.p=end;
                return end.y<floor_-.5f;
            }
            if (p.kind==Kind::Spray && next==c && c->material==BlockType::Water &&
                std::min(p.p.y,end.y)>c->top-.5f) {
                // Spray disappears on contact. Within a water cell the swept
                // distance is linear on either side of the mesh diagonal.
                if (p.p.y<=Surface(p.p,*c) || end.y<=Surface(end,*c)) return true;
                const float side=(p.p.x-std::floor(p.p.x+.5f))-(p.p.z-std::floor(p.p.z+.5f));
                const float across=delta.z-delta.x;
                if (across!=0.f) {
                    const float t=side/across;
                    if (t>0 && t<1) {
                        const Vec mid=p.p+delta*t;
                        if (mid.y<=Surface(mid,*c)) return true;
                    }
                }
                p.p=end;
                return false;
            }
            // The powder lies above the solid voxel. Land on the first
            // covered top crossed during this step, including at a seam.
            if (delta.y<0 && (c->snowDepth>0 || (next && next->snowDepth>0))) {
                for (auto* col : {c,next}) {
                    if (!col || col->snowDepth<=0) continue;
                    const float t=(col->top+.5f+col->snowDepth-p.p.y)/delta.y;
                    if (t<0 || t>1) continue;
                    Vec q=p.p+delta*t;
                    if (Below(q)!=col) continue;
                    q.y+=.018f;
                    if (p.kind==Kind::Rain) Splash(q,false,0);
                    else if (p.kind==Kind::Snow) Emit({q,{},0,.3f,p.size,p.phase,Kind::Melt,false});
                    return true;
                }
            }
            // Crossings and overhangs still need an exact voxel traversal.
            if (auto hit = TraceMotion(*snapshot_,origin_,p.p,delta)) {
                if (hit->type==BlockType::Air || p.kind==Kind::Spray) return true;
                const Vec q=p.p+delta*hit->fraction;
                const float surface = hit->type==BlockType::Water
                    ? hit->cell.y-.5f + float(snapshot_->WaterHeight(hit->cell,
                        q.x+.5f-(hit->cell.x-origin_.x),q.z+.5f-(hit->cell.z-origin_.z)))
                    : hit->cell.y+.5f;
                const bool top = std::abs(q.y-surface)<.001f;
                const auto contact = q+(top ? Vec{0,.018f,0} : -delta*.02f);
                if (p.kind==Kind::Snow)
                    Emit({contact,{},0,.30f,p.size,p.phase,Kind::Melt,false});
                else Splash(contact,top && hit->type==BlockType::Water,0);
                return true;
            }
            p.p=end;
            return !next || !next->known || p.p.y<floor_-.5f ||
                   (Falling(p.kind) && p.p.y<=next->top+.5f+next->snowDepth && p.p.y<=Surface(p.p,*next));
        };
        size_t alive = 0;
        for (auto& p : particles_) {
            if (expired(p)) continue;
            if (&particles_[alive]!=&p) particles_[alive]=p;
            ++alive;
        }
        particles_.resize(alive);
        particles_.insert(particles_.end(),births_.begin(),births_.end());
        if (particles_.size()>MaxParticles) {
            std::nth_element(particles_.begin(),particles_.begin()+MaxParticles,particles_.end(),
                [&](const Particle& a,const Particle& b){return (a.p-eye).LengthSquared()<(b.p-eye).LengthSquared();});
            particles_.resize(MaxParticles);
        }
    }

    void Weather::BuildCover(Vec eye,Vec translation) {
        cover_.clear();
        if (pack_.depth<=0) return;
        // Stay within the full-resolution terrain around the camera. The
        // material fades at the outer edge before coarser LODs take over.
        constexpr int radius=2*VoxelChunk::Size;
        const int cx=int(eye.x), cz=int(eye.z);
        for (int x=std::max(0,cx-radius);x<std::min(width_,cx+radius+1);++x)
            for (int z=std::max(0,cz-radius);z<std::min(depth_,cz+radius+1);++z) {
                const auto& col=columns_[x*depth_+z];
                if (col.snowDepth<=0) continue;
                const Vec base{float(x),col.top+.5f,float(z)};
                if (Horizontal(base-eye)<=radius*radius)
                    cover_.push_back({base+translation,col.snowDepth});
            }
    }

    void Weather::BuildSprites(Vec eye,Vec translation) {
        sprites_.clear();
        // Interpolate the last collision-tested step on high refresh displays.
        // Extrapolating the leading tip would let fast drops pass through roofs.
        const float lag = Dt - float(elapsed_);
        for (const auto& p : particles_) {
            const float f=p.age/p.life;
            const bool ring = p.kind==Kind::Ring || p.kind==Kind::Foam;
            const float size = p.size*(ring ? .16f+.84f*f : p.kind==Kind::Melt ? 1.f-.8f*f : 1.f);
            const float height = p.kind==Kind::Rain ? (.008f+.005f*p.phase)*p.velocity.Length() : size;
            float fade = Falling(p.kind) ? Clamp(p.age*6.f) : Clamp((1-f)*1.75f);
            if (!p.waterfall) fade *= Clamp((Radius-std::sqrt(Horizontal(p.p-eye)))/4.f);
            if (fade<=0) continue;
            const auto center = Falling(p.kind) ? p.p - p.velocity*lag : p.p;
            const float angle = p.phase*Tau + (p.kind==Kind::Snow
                ? (p.age-lag)*(p.phase-.5f)*3.6f : p.age*(.8f+1.6f*p.phase));
            sprites_.push_back({center+translation,{size,p.velocity,height,float(p.kind),
                                fade,angle,p.phase}});
        }
    }

    void Weather::Update(double seconds,Vec eye,Cell renderOrigin) {
        if (!snapshot_) return;
        const auto translation = Offset(origin_,renderOrigin);
        eye -= translation;
        // The small non-streaming preview is viewed from outside its bounds.
        eye.x=std::clamp(eye.x,0.f,float(width_-1));
        eye.z=std::clamp(eye.z,0.f,float(depth_-1));
        if (impacts_.size()>MaxFalls) {
            std::partial_sort(impacts_.begin(),impacts_.begin()+MaxFalls,impacts_.end(),
                [&](const Waterfall& a,const Waterfall& b) {
                    const auto da=Horizontal(Offset(a.impact,origin_)-eye);
                    const auto db=Horizontal(Offset(b.impact,origin_)-eye);
                    return std::tie(da,a.source.x,a.source.z)<std::tie(db,b.source.x,b.source.z);
                });
        }
        // Cosmetic effects must not amplify a slow frame into a growing
        // backlog. Preserve the fractional step at normal frame rates.
        elapsed_ += std::clamp(seconds,0.,Step*MaxStepsPerFrame);
        while (elapsed_+1.e-10>=Step) {
            Tick(eye);
            elapsed_ -= Step;
        }
        BuildCover(eye,translation);
        BuildSprites(eye,translation);
    }

    std::size_t Weather::PoolBytes() const {
        return (particles_.capacity()+births_.capacity())*sizeof(Particle)
             + sprites_.capacity()*sizeof(WeatherSprite) + (falls_.capacity()+impacts_.capacity())*sizeof(Waterfall)
             + columns_.capacity()*sizeof(Column) + cover_.capacity()*sizeof(SnowCap)
             + pack_.local.size()*sizeof(decltype(pack_.local)::value_type) + routeBytes_;
    }
}
