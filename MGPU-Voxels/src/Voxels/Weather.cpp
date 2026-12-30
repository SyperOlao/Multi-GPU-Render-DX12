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
        snapshot_.reset();
        columns_.clear();
        width_ = depth_ = 0;
        particles_.clear();
        sprites_.clear();
        births_.clear();
        falls_.clear();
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
        if (options.mode != options_.mode) {
            climateReady_ = false;
            emission_ = 0;
        }
        const bool changed = options.waterfalls != options_.waterfalls;
        options_ = options;
        if (!options.Enabled()) Reset();
        else if (changed && snapshot_) FindFalls();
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

    float Weather::Surface(Vec p, const Column& column) const {
        if (column.material!=BlockType::Water || snapshot_->PartialWater().empty()) return column.top+.5f;
        const int x = int(std::floor(p.x+.5f)), z = int(std::floor(p.z+.5f));
        return column.top-.5f + float(snapshot_->WaterHeight({origin_.x+x,column.top,origin_.z+z},
                                                            p.x+.5f-x,p.z+.5f-z));
    }

    void Weather::PublishChanges(const VoxelWorld& world,const TerrainStream& terrain,
                               const std::vector<Cell>& changes) {
        // The procedural climate and obstacles above the window have not
        // changed. Refresh edited columns for solid blocks and fluid alike.
        std::set<std::pair<int,int>> owners;
        for (Cell p : changes) {
            if (!At(p.x,p.z)) continue;
            const auto type = world.GetBlock(p);
            if (!snapshot_->SetBlock(p,type,world.WaterLevel(p))) continue;
            auto& col = *At(p.x,p.z);
            if (p.y < col.top) continue;
            col.top = p.y;
            col.material = type;
            while (col.material==BlockType::Air && col.top>floor_)
                col.material = world.GetBlock({p.x,--col.top,p.z});
            if (col.material==BlockType::Air) col.top = floor_-1;
            if (!terrain.Columns(Locate(p).chunk)) col.ground = col.top;
            if (!options_.waterfalls) continue;
            // A spring in the next chunk can land on this column.
            for (int d : {-1,0,1}) {
                owners.emplace(ChunkIndex(p.x+d),ChunkIndex(p.z));
                owners.emplace(ChunkIndex(p.x),ChunkIndex(p.z+d));
            }
        }
        if (owners.empty()) return;
        falls_.erase(std::remove_if(falls_.begin(),falls_.end(),[&](const Waterfall& f) {
            return owners.count({ChunkIndex(f.source.x),ChunkIndex(f.source.z)})!=0;
        }),falls_.end());
        for (const auto& [cx,cz] : owners)
            if (At(cx*VoxelChunk::Size,cz*VoxelChunk::Size)) FindFall(cx,cz);
    }

    void Weather::Publish(const VoxelWorld& world,const TerrainStream& terrain,
                          const std::vector<Cell>& changes, bool streaming) {
        const auto& w = terrain.Config().world;
        if (!options_.Enabled() || terrain.Config().stage6) { Reset(); return; }
        if (snapshot_ && (!(world_ == w) || snapshot_->WorldId()!=world.WorldId())) Reset();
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
        if (snapshot_ && !changes.empty() && snapshot_->Bounds()==bounds) {
            PublishChanges(world,terrain,changes);
            return;
        }
        if (!snapshot_) rng_.seed(w.seed ^ 0xacf9476du);
        world_ = w;
        const auto low = FirstCell(bounds.first);
        const auto high = FirstCell({bounds.last.x+1,bounds.last.y+1,bounds.last.z+1});
        const Cell next{low.x,0,low.z};
        for (auto& p : particles_) p.p += Offset(origin_,next);

        const auto previous=origin_;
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
        const auto oldBounds=snapshot_ ? snapshot_->Bounds() : bounds;
        snapshot_.emplace(world,bounds);
        if (!overlap || !options_.waterfalls) {
            FindFalls();
            return;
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
    }

    void Weather::FindFalls() {
        falls_.clear();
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
        const float blend = climateReady_ ? .025f : 1.f;
        density_ += (probability-density_)*blend;
        snow_ += (targetSnow-snow_)*blend;
        climateReady_ = true;
        const float angle = options_.windAngle*(Tau/360);
        const Vec wind = Vec{std::cos(angle),0,std::sin(angle)}*float(options_.windSpeed);
        const float time = float(ticks_%36000)*Dt;
        // Snow spends longer in the volume. Scale the rate to keep the particle
        // density roughly constant through a gradual change of climate.
        if (mode!=Precipitation::Clear && options_.intensity) {
            emission_ += Dt * options_.intensity * 36.f;
            while (emission_>=1) {
                emission_ -= 1;
                if (Random()>density_) continue;
                const bool flake = Random()<snow_;
                if (flake && Random()>.18f) continue;
                const float a=Tau*Random(), r=Radius*std::sqrt(Random());
                Vec p = eye + Vec{std::cos(a)*r,0,std::sin(a)*r};
                const auto c = Below(p);
                if (!c || !c->known) continue;
                p.y = std::min(float(ceiling_)+.4f,std::max(eye.y+9,c->top+5.f)+Random()*3);
                if (p.y<=c->top+.55f) continue;
                const float speed = flake ? 1.7f+1.6f*Random() : 23+11*Random();
                const float size = flake ? .032f+.056f*Random() : .010f+.009f*Random();
                Emit({p,{0,-speed,0},0,flake ? 15.f : 3.f,size,Random(),flake ? Kind::Snow : Kind::Rain,false});
            }
        }
        unsigned active = 0;
        for (const auto& f : falls_) {
            const auto impact = Offset(f.impact,origin_);
            if (Horizontal(impact-eye)>48*48 || ++active>MaxFalls) continue;
            if (ticks_%3==0) {
                auto contact = impact+Vec{.64f*Random()-.32f,0,.64f*Random()-.32f};
                contact.y = Surface(contact,*Below(contact))+.025f;
                Splash(contact,f.target==BlockType::Water,f.Drop());
            }
        }

        // Test the whole swept segment, including when a step crosses a voxel.
        const auto expired = [&](Particle& p) {
            p.age += Dt;
            if (p.age>=p.life || Horizontal(p.p-eye)>(p.waterfall ? 50*50 : 30*30)) return true;
            const auto c = Below(p.p);
            if (!c || !c->known) return true;
            const float topY = p.p.y>c->top+.55f ? c->top+.5f : Surface(p.p,*c);
            if (Falling(p.kind) && p.p.y<=topY) return true;
            if (p.kind==Kind::Foam || p.kind==Kind::Ring)
                return c->material!=BlockType::Water || std::abs(topY-p.p.y)>.05f;
            if (p.kind==Kind::Melt) return topY>p.p.y;
            if (p.kind==Kind::Spray) p.velocity.y -= 19.f*Dt;
            else {
                const float flutter = p.kind==Kind::Snow ? .65f : 0.f;
                const float phase = time*2.7f + Tau*p.phase;
                p.velocity.x = wind.x + flutter*std::cos(phase);
                p.velocity.z = wind.z + flutter*std::sin(phase);
            }
            const auto delta = p.velocity*Dt;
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
            p.p+=delta;
            const auto next = Below(p.p);
            return !next || !next->known || p.p.y<floor_-.5f ||
                   (Falling(p.kind) && p.p.y<=next->top+.5f && p.p.y<=Surface(p.p,*next));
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

    void Weather::BuildSprites(Vec eye,Vec translation) {
        sprites_.clear();
        const float time = float(ticks_%36000)*Dt;
        unsigned active = 0;
        for (const auto& f : falls_) {
            const auto start = Offset(f.source,origin_);
            const auto impact = Offset(f.impact,origin_);
            if (Horizontal(impact-eye)>48*48 || ++active>MaxFalls) continue;
            const Vec outward{impact.x-start.x,0,impact.z-start.z};
            const Vec across{outward.z,0,-outward.x};
            const float length = start.y+1.f-Surface(impact,*Below(impact));
            const int segments = std::min(int(MaxSegments),int(std::ceil(length*2)));
            // A rounded lip joins a vertical sheet. Adjacent spans share the
            // exact same edge. Sort short spans individually with water.
            const auto point = [&](float d) {
                const float t=Clamp(d/1.05f);
                const float descent = std::max(.08f*d,d-.4f);
                return start + Vec{0,.61f-descent,0} + outward*(.32f+.68f*(1-(1-t)*(1-t)));
            };
            const auto hash=world_.Sample(NoiseDomain::Springs,f.source.x,f.source.y,f.source.z);
            const float seed=float(hash%97)/97;
            for (int i=0;i<segments;++i) {
                // Keep the first span above the ledge even on very tall falls.
                const float a=i==0 ? 0.f : .45f+(length-.45f)*(i-1)/(segments-1);
                const float b=.45f+(length-.45f)*i/(segments-1);
                const auto p=point(a),q=point(b);
                // Curve the sides back towards the rock. The integer part
                // of variation selects the strip in the continuous texture.
                const Vec edges[] = {-across*.47f-outward*.16f,-across*.25f,
                                      across*.25f,across*.47f-outward*.16f};
                for (int k=0;k<3;++k) {
                    const auto left=edges[k], right=edges[k+1];
                    sprites_.push_back({(p+q+left+right)*.5f+translation,
                        {(right-left)*.5f,(a+b)*.5f,(q-p)*.5f,(b-a)*.5f,
                         float(Kind::Stream),length,time,seed+k}});
                }
            }
        }
        for (const auto& p : particles_) {
            const float f=p.age/p.life;
            const bool ring = p.kind==Kind::Ring || p.kind==Kind::Foam;
            const float size = p.size*(ring ? .16f+.84f*f : 1.f);
            const float height = p.kind==Kind::Rain ? .016f*p.velocity.Length() : size;
            float fade = Falling(p.kind) ? Clamp(p.age*6.f) : Clamp((1-f)*1.75f);
            if (!p.waterfall) fade *= Clamp((30.f-std::sqrt(Horizontal(p.p-eye)))/7.f);
            if (fade<=0) continue;
            sprites_.push_back({p.p+translation,{{},size,p.velocity,height,float(p.kind),
                                fade,p.phase*Tau+p.age*(.8f+1.6f*p.phase),p.phase}});
        }
    }

    void Weather::Update(double seconds,Vec eye,Cell renderOrigin) {
        if (!snapshot_) return;
        const auto translation = Offset(origin_,renderOrigin);
        eye -= translation;
        // The small non-streaming preview is viewed from outside its bounds.
        eye.x=std::clamp(eye.x,0.f,float(width_-1));
        eye.z=std::clamp(eye.z,0.f,float(depth_-1));
        if (falls_.size()>MaxFalls) {
            std::partial_sort(falls_.begin(),falls_.begin()+MaxFalls,falls_.end(),
                [&](const Waterfall& a,const Waterfall& b) {
                    const auto da=Horizontal(Offset(a.impact,origin_)-eye);
                    const auto db=Horizontal(Offset(b.impact,origin_)-eye);
                    return std::tie(da,a.source.x,a.source.z)<std::tie(db,b.source.x,b.source.z);
                });
        }
        elapsed_ += std::clamp(seconds,0.,.25);
        while (elapsed_+1.e-10>=Step) {
            Tick(eye);
            elapsed_ -= Step;
        }
        BuildSprites(eye,translation);
    }

    std::size_t Weather::PoolBytes() const {
        return (particles_.capacity()+births_.capacity())*sizeof(Particle)
             + sprites_.capacity()*sizeof(WeatherSprite) + falls_.capacity()*sizeof(Waterfall)
             + columns_.capacity()*sizeof(Column);
    }
}
